// Layout is produced by lib/web. Paint its boxes and inline fragments in CSS
// pixels. The same rectangles drive pointer hit testing and keyboard navigation.
#include "page.h"
#include <cmath>

namespace ripple
{
using web::BoxType;
namespace
{
float radius(const web::ComputedStyle& s, Rect r)
{
    auto v = s.radius[0];
    return std::clamp(v.kind == web::Length::Percent ? v.v * r.w / 100 : v.v, 0.f, std::min(r.w, r.h) / 2);
}
bool visible(Rect r, float w, float h)
{
    return r.w > 0 && r.h > 0 && r.w < 100000 && r.h < 100000 && r.x < w && r.y < h && r.right() > 0 &&
           r.bottom() > 0;
}
}
bool Page::addHit(Rect r, web::Node* node)
{
    // Keep the last frame's hit regions for canvas updates. Resolving a
    // relative link can involve file lookups for locally saved pages.
    if (!node || (!hitsDirty && hover.empty())) return false;
    auto* el = node->isElement() ? node->asElement() : node->parentElement();
    if (!el) return false;
    auto url = link(el);
    bool hovered = !hover.empty() && url == hover;
    if (!hitsDirty) return hovered;
    auto* style = web::styleOf(el);
    if (style && style->pointerEventsNone) return hovered;
    auto* control = el->closest(web::T_button);
    if (!control && (el->is(web::T_input) || el->is(web::T_textarea))) control = el;
    if (control && control->hasAttr("disabled")) return hovered;
    if (control || !url.empty() || (script && !paused)) hits.push_back({r, std::move(url), control, el});
    return hovered;
}
void Page::paintGradient(mk::Painter& p, const web::Gradient& gradient, Rect r, float curve)
{
    const auto& stops = gradient.stops;
    bool radial = gradient.kind == web::Gradient::Radial;
    float cx = radial ? css->resolve(gradient.centerX, r.w) : 0;
    float cy = radial ? css->resolve(gradient.centerY, r.h) : 0;
    float range = std::max(r.w, r.h) * .82f;
    if (!radial)
        range = std::clamp(css->resolve(stops.front().position, r.h), 0.f, r.h);
    else if (!stops.back().position.isAuto())
        range = css->resolve(stops.back().position, range);
    auto from = stops.front().color.argb, to = stops.back().color.argb;
    auto draw = [&](mk::Painter& target, Rect box) {
        if (!radial) {
            target.gradient({box.x, box.y + range, box.w, box.h - range}, curve, from, to);
        } else if (auto* path = gfx_path_create()) {
            auto paint = gfx_paint_radial(box.x + cx, box.y + cy, std::max(1.f, range), from, to);
            gfx_path_rrect(path, {box.x, box.y, box.w, box.h}, curve);
            gfx_fill_path(target.canvas(), path, &paint, GFX_NONZERO);
            gfx_path_destroy(path);
        }
    };

    // A CSS rebuild replaces every gradient object. Key by resolved paint
    // values so a moving canvas or a changed caption can reuse the background.
    constexpr int budget = 3 * 1024 * 1024; // pixels per active document
    if (!script || r.w < 1 || r.h < 1 || r.w > 4096 || r.h > 4096 || r.w * r.h < 4096 ||
        r.w * r.h > budget / 2 || r.w != int(r.w) || r.h != int(r.h)) {
        draw(p, r);
        return;
    }
    GradientKey key{int(r.w), int(r.h), curve, cx, cy, range, from, to, radial};
    int occupied = key.width * key.height;
    for (auto it = gradients.begin(); it != gradients.end(); ++it) {
        if (it->key == key) {
            p.image(it->image, r);
            std::rotate(it, it + 1, gradients.end());
            return;
        }
        occupied += it->key.width * it->key.height;
    }
    while (!gradients.empty() && (occupied > budget || gradients.size() >= 12)) {
        const auto& old = gradients.front().key;
        occupied -= old.width * old.height;
        gradients.erase(gradients.begin());
    }
    auto* tile = gfx_surface_create(key.width, key.height);
    if (!tile) {
        draw(p, r);
        return;
    }
    gfx_canvas canvas;
    gfx_canvas_init(&canvas, tile);
    mk::Painter target(&canvas);
    draw(target, {0, 0, r.w, r.h});
    gfx_canvas_finish(&canvas);
    tile->opaque = !curve && (radial || range == 0) && (from >> 24) == 255 && (to >> 24) == 255;
    gradients.push_back({key, mk::Image(tile)});
    p.image(gradients.back().image, r);
}
void Page::paintSurface(mk::Painter& p, Box* b, Rect r)
{
    const auto& s = *b->style;
    float curve = radius(s, r);
    auto* el = b->element();
    if (s.backgroundColor.a()) p.fill(r, curve, s.backgroundColor.argb);
    if (s.background) {
        auto layers = s.background->value.layers();
        for (size_t i = layers.size(); i--;) {
            const auto& layer = layers[i];
            const auto& img = layer.image;
            if (img.gradient && img.gradient->stops.size() >= 2) {
                paintGradient(p, *img.gradient, r, curve);
            } else if (img.kind == web::BgImage::Url) {
                auto it = backgrounds.find(img.url);
                if (it == backgrounds.end() || !it->second) continue;
                const auto& pixels = it->second;
                if (layer.size.kind == web::BgSize::Cover)
                    p.imageFill(pixels, r, curve);
                else if (layer.size.kind == web::BgSize::Contain)
                    p.imageFit(pixels, r, curve);
                else {
                    float w = css->resolve(layer.size.w, r.w), h = css->resolve(layer.size.h, r.h);
                    if (w <= 0) w = h <= 0 ? float(pixels.width()) : h * pixels.width() / pixels.height();
                    if (h <= 0) h = w * pixels.height() / pixels.width();
                    float dx = css->resolve(layer.x, r.w - w), dy = css->resolve(layer.y, r.h - h);
                    p.save();
                    p.clip(r, curve);
                    p.image(pixels, {r.x + dx, r.y + dy, w, h});
                    p.restore();
                }
            }
        }
    }
    if (s.usedBorder(0) > 0 && s.usedBorder(0) == s.usedBorder(1) && s.usedBorder(1) == s.usedBorder(2) &&
        s.usedBorder(2) == s.usedBorder(3)) {
        p.stroke(r, curve, std::min(s.usedBorder(0), std::min(r.w, r.h) / 2), s.borderColor[0].argb);
    } else {
        for (int i = 0; i < 4; i++) {
            float v = s.usedBorder(i);
            if (v <= 0 || v > 1024) continue;
            Rect e = i == 0   ? Rect{r.x, r.y, r.w, v}
                     : i == 1 ? Rect{r.right() - v, r.y, v, r.h}
                     : i == 2 ? Rect{r.x, r.bottom() - v, r.w, v}
                              : Rect{r.x, r.y, v, r.h};
            p.fill(e, s.borderColor[i].argb);
        }
    }
    if (addHit(r, el) && el && el->is(web::T_a)) p.fill(r, curve, 0x1a1977ff);
}
void Page::image(mk::Painter& p, Box* b, Rect r)
{
    auto* el = b->element();
    if (!el) return;
    const auto& s = *b->style;
    if (el->is(web::T_canvas)) {
        paintCanvas(p, el, r.inset(
            {b->contentLeft(), b->contentTop(), b->border[1] + b->padding[1], b->border[2] + b->padding[2]}));
    } else if (b->image && b->image->pixels) {
        Rect content = r.inset(
            {b->contentLeft(), b->contentTop(), b->border[1] + b->padding[1], b->border[2] + b->padding[2]});
        if (content.empty()) return;
        if (s.objectFit == web::ObjectFit::Cover)
            p.imageFill(b->image->pixels, content, radius(s, r));
        else
            p.imageFit(b->image->pixels, content, radius(s, r));
    } else if (el->is(web::T_input)) {
        bool button = el->attrValue("type") == "submit";
        p.fill(r, 6, button ? 0xff146ee8 : 0xfff8faff);
        p.stroke(r, 6, 1, 0xffbdcadd);
        p.text(controlLabel(el), r.inset({6, 0}), {14}, button ? 0xffffffff : 0xff213251,
               button ? mk::TextAlign::Center : mk::TextAlign::Left);
    } else if (el->ns == web::NS_SVG) {
        if (!vectors.count(el) && vectors.size() < 80) {
            auto svg = web::serialize(el, true);
            gfx_svg* doc = svg.size() <= 128 * 1024 ? gfx_svg_parse(svg.data(), svg.size()) : nullptr;
            vectors.emplace(el, std::shared_ptr<gfx_svg>(doc, gfx_svg_destroy));
        }
        auto it = vectors.find(el);
        if (it != vectors.end() && it->second)
            gfx_svg_draw(p.canvas(), it->second.get(), {r.x, r.y, r.w, r.h}, s.color.argb);
    } else {
        p.text(el->attrValue("alt"), r, {14}, s.color.argb);
    }
}
void Page::fragment(mk::Painter& p, const web::Fragment& f, Rect r)
{
    auto* b = f.box;
    if (!b || !b->style || b->style->visibility != web::Visibility::Visible || b->style->opacity <= 0) return;
    if (b->type == BoxType::Inline) {
        paintSurface(p, b, r);
        return;
    }
    if (b->type != BoxType::Text || !f.length || f.start > b->text.size() || f.length > b->text.size() - f.start)
        return;
    const auto& s = *b->style;
    auto& font = b->font;
    if (!font.face || font.size < 1 || font.size > 512) return;
    bool hovered = addHit(r, b->node);
    auto col = s.color.argb;
    float baseline = r.y + f.baseline;
    std::string_view text(b->text.data() + f.start, f.length);
    if (!find.empty() && base::matches(text, find)) p.fill(r, 2, 0xbfffd851);
    if (text.find("✧") == string::npos) {
        gfx_draw_text(p.canvas(), font.face, font.size, r.x, baseline, text.data(), int(text.size()), col);
    } else {
        // Inter has no U+2727. Keep its advance, drawing a four-pointed star
        // with the same baseline and foreground as the surrounding glyphs.
        float x = r.x;
        for (size_t at = 0; at < text.size();) {
            auto pos = text.find("✧", at);
            size_t n = (pos == string::npos ? text.size() : pos) - at;
            if (n) {
                gfx_draw_text(p.canvas(), font.face, font.size, x, baseline, text.data() + at, int(n), col);
                x += web::FontCache::width(font, text.data() + at, n);
            }
            if (pos == string::npos) break;
            float step = gfx_text_width(font.face, font.size, "✧", 3);
            float cx = x + step / 2, cy = baseline - font.size * .36f, rx = step * .45f, ry = font.size * .36f;
            if (auto* path = gfx_path_create()) {
                gfx_path_move(path, cx, cy - ry);
                gfx_path_quad(path, cx + rx * .16f, cy - ry * .18f, cx + rx, cy);
                gfx_path_quad(path, cx + rx * .16f, cy + ry * .18f, cx, cy + ry);
                gfx_path_quad(path, cx - rx * .16f, cy + ry * .18f, cx - rx, cy);
                gfx_path_quad(path, cx - rx * .16f, cy - ry * .18f, cx, cy - ry);
                auto paint = gfx_paint_color(col);
                gfx_stroke_path(p.canvas(), path, &paint, std::max(1.f, font.size * .049f), GFX_CAP_ROUND,
                                GFX_JOIN_ROUND);
                gfx_path_destroy(path);
            }
            x += step;
            at = pos + 3;
        }
    }
    if (f.ellipsis || f.hyphen)
        gfx_draw_text(p.canvas(), font.face, font.size, r.right(), baseline, f.ellipsis ? "…" : "-",
                      f.ellipsis ? 3 : 1, col);
    auto flags = s.inheritedDecorations | s.textDecoration;
    if ((flags & web::TD_UNDERLINE) || hovered) p.hline(r.x, baseline + 2, r.w, col);
    if (flags & web::TD_LINE_THROUGH) p.hline(r.x, baseline - font.size * .3f, r.w, col);
}
void Page::drawBox(mk::Painter& p, Box* b, float x, float y, float top)
{
    if (!b || !b->style || b->type == BoxType::Text || b->type == BoxType::LineBreak) return;
    const auto& s = *b->style;
    if (s.opacity <= 0 || s.visibility == web::Visibility::Collapse) return;
    x += b->x;
    y += b->y;
    // A transparent scripted header often relies on JS to add a backing
    // after scrolling. In the script-free view let it travel with its page
    // so the navigation cannot obscure the text and links underneath it.
    auto* el = b->element();
    bool header = el && (el->is(web::T_header) || el->is(web::T_nav));
    if (s.position == web::Position::Fixed && !(scripted && header && s.backgroundColor.a() < 32)) y += top;
    if (s.transform)
        for (const auto& op : s.transform->value) {
            if (op.kind == web::TransformOp::Translate) {
                x += css->resolve(op.x, b->w);
                y += css->resolve(op.y, b->h);
            }
        }
    Rect r{x, y, b->w, b->h};
    bool show = visible(r, width, height);
    if (show && b->type != BoxType::Inline && s.visibility == web::Visibility::Visible) {
        paintSurface(p, b, r);
        if (b->type == BoxType::Replaced) image(p, b, r);
        if (b->type == BoxType::Marker) {
            if (b->text.empty())
                p.circle(r.center(), 2.5f, s.color.argb);
            else
                p.text(b->text, r, {s.fontSize}, s.color.argb, mk::TextAlign::Right);
        }
    }
    bool clip = show && b->type != BoxType::Inline &&
                (s.overflowX == web::Overflow::Hidden || s.overflowY == web::Overflow::Hidden);
    if (clip) {
        p.save();
        p.clip(r, radius(s, r));
    }
    if (b->inlineContent) {
        for (const auto& f : b->inlineContent->fragments) {
            Rect part{x + f.x, y + f.y, f.w, f.h};
            if (visible(part, width, height)) fragment(p, f, part);
        }
    }
    // Keep positioned overlays behind positive z-index captions and controls.
    auto layer = [](const Box* c) { return c->style && !c->style->zAuto ? c->style->zIndex : 0; };
    bool sorted = false;
    for (auto* ch = b->firstChild; ch && ch->next; ch = ch->next)
        if (layer(ch) > layer(ch->next)) {
            sorted = true;
            break;
        }
    if (sorted) {
        vector<Box*> children;
        for (auto* ch = b->firstChild; ch; ch = ch->next)
            children.push_back(ch);
        std::stable_sort(children.begin(), children.end(), [&](auto* a, auto* b) { return layer(a) < layer(b); });
        for (auto* ch : children)
            drawBox(p, ch, x, y, top);
    } else
        for (auto* child = b->firstChild; child; child = child->next)
            drawBox(p, child, x, y, top);
    if (clip) p.restore();
}
void Page::paint(mk::Painter& p, float top)
{
    if (!tree) {
        hits.clear();
        hitsDirty = true;
        return;
    }
    bool scripts = script && !paused;
    hitsDirty = hitsDirty || top != hitTop || scripts != hitScripts;
    if (hitsDirty) hits.clear();
    auto* root = tree->root();
    mk::Color bg = 0xffffffff;
    for (auto* e : {doc.documentElement(), doc.body()}) {
        if (!e) continue;
        auto* s = web::styleOf(e);
        if (s && s->backgroundColor.a() == 255) {
            bg = s->backgroundColor.argb;
            break;
        }
    }
    p.fill({0, 0, width, height}, bg);
    drawBox(p, root, 0, -top, top);
    hitTop = top;
    hitScripts = scripts;
    hitsDirty = false;
}
}
