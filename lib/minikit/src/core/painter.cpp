#include <minikit/painter.h>

#include <cmath>

#include "image.h"
#include "theme.h"

namespace mk {

// Edges of rectangles are moved to whole device pixels, so that everything is
// crisp at every scale.  Rotated canvases are left alone.
namespace {

const gfx_matrix& matrix(const gfx_canvas* c) { return c->state[std::min(c->depth, GFX_STATE_MAX - 1)].matrix; }
bool upright(const gfx_matrix& m) { return m.b == 0 && m.c == 0 && m.a > 0 && m.d > 0; }

float snapX(const gfx_matrix& m, float x) { return (std::floor(m.a * x + m.e + 0.5f) - m.e) / m.a; }
float snapY(const gfx_matrix& m, float y) { return (std::floor(m.d * y + m.f + 0.5f) - m.f) / m.d; }

gfx_rectf snapped(const gfx_canvas* c, Rect r)
{
    const gfx_matrix& m = matrix(c);
    if (!upright(m)) return {r.x, r.y, r.w, r.h};
    float x0 = snapX(m, r.x), y0 = snapY(m, r.y);
    float x1 = snapX(m, r.right()), y1 = snapY(m, r.bottom());
    // Something that should be visible never rounds away completely.
    if (r.w > 0 && x1 <= x0) x1 = x0 + 1 / m.a;
    if (r.h > 0 && y1 <= y0) y1 = y0 + 1 / m.d;
    return {x0, y0, x1 - x0, y1 - y0};
}

// Line widths are whole pixels, at least one.
float snappedWidth(const gfx_canvas* c, float width)
{
    const gfx_matrix& m = matrix(c);
    if (!upright(m)) return width;
    return std::max(1.0f, std::floor(width * m.a + 0.5f)) / m.a;
}

bool nothing(Color c) { return (c >> 24) == 0; }

float baselineIn(const gfx_canvas* c, Rect r, const Font& font, gfx_font* face)
{
    gfx_font_metrics fm = gfx_font_measure(face, font.size);
    // Centring the capitals looks right for labels of buttons and rows.
    float y = r.y + (r.h + fm.cap_height) / 2;
    const gfx_matrix& m = matrix(c);
    return upright(m) ? snapY(m, y) : y;
}

gfx_align toGfx(TextAlign a)
{
    return a == TextAlign::Center ? GFX_ALIGN_CENTER : a == TextAlign::Right ? GFX_ALIGN_RIGHT
                                                                             : GFX_ALIGN_LEFT;
}
int length(std::string_view s) { return static_cast<int>(std::min<size_t>(s.size(), 1u << 30)); }

}  // namespace

void Painter::fill(Rect r, Color color)
{
    if (!r.empty() && !nothing(color)) gfx_fill_rect(c_, snapped(c_, r), color);
}
void Painter::fill(Rect r, float radius, Color color)
{
    if (r.empty() || nothing(color)) return;
    gfx_rectf s = snapped(c_, r);
    if (radius <= 0) gfx_fill_rect(c_, s, color);
    else gfx_fill_rrect(c_, s, std::min(radius, std::min(s.w, s.h) / 2), color);
}
void Painter::stroke(Rect r, float radius, float width, Color color)
{
    if (r.empty() || nothing(color)) return;
    gfx_rectf s = snapped(c_, r);
    float w = snappedWidth(c_, width);
    if (radius <= 0) {
        // Four bars meet exactly; a stroked path would blend its corners twice.
        w = std::min(w, std::min(s.w, s.h) / 2);
        gfx_fill_rect(c_, {s.x, s.y, s.w, w}, color);
        gfx_fill_rect(c_, {s.x, s.y + s.h - w, s.w, w}, color);
        gfx_fill_rect(c_, {s.x, s.y + w, w, s.h - 2 * w}, color);
        gfx_fill_rect(c_, {s.x + s.w - w, s.y + w, w, s.h - 2 * w}, color);
        return;
    }
    // gfx strokes along the centre of the line.
    gfx_rectf mid = {s.x + w / 2, s.y + w / 2, s.w - w, s.h - w};
    if (mid.w <= 0 || mid.h <= 0) return;
    float rad = std::min(std::max(0.0f, radius - w / 2), std::min(mid.w, mid.h) / 2);
    gfx_stroke_rrect(c_, mid, rad, w, color);
}
void Painter::gradient(Rect r, float radius, Color top, Color bottom)
{
    if (r.empty()) return;
    gfx_rectf s = snapped(c_, r);
    gfx_path* path = gfx_path_create();
    if (!path) return;
    if (radius > 0) gfx_path_rrect(path, s, std::min(radius, std::min(s.w, s.h) / 2));
    else gfx_path_rect(path, s);
    gfx_paint paint = gfx_paint_linear(s.x, s.y, top, s.x, s.y + s.h, bottom);
    gfx_fill_path(c_, path, &paint, GFX_NONZERO);
    gfx_path_destroy(path);
}
void Painter::circle(Point center, float radius, Color color)
{
    if (radius > 0 && !nothing(color)) gfx_fill_circle(c_, center.x, center.y, radius, color);
}
void Painter::line(Point a, Point b, float width, Color color)
{
    if (!nothing(color)) gfx_line(c_, a.x, a.y, b.x, b.y, width, color);
}
void Painter::hline(float x, float y, float w, Color color)
{
    if (w <= 0 || nothing(color)) return;
    const gfx_matrix& m = matrix(c_);
    float pixel = upright(m) ? 1 / m.d : 1;
    gfx_rectf s = snapped(c_, {x, y, w, pixel});
    gfx_fill_rect(c_, {s.x, s.y, s.w, pixel}, color);
}
void Painter::vline(float x, float y, float h, Color color)
{
    if (h <= 0 || nothing(color)) return;
    const gfx_matrix& m = matrix(c_);
    float pixel = upright(m) ? 1 / m.a : 1;
    gfx_rectf s = snapped(c_, {x, y, pixel, h});
    gfx_fill_rect(c_, {s.x, s.y, pixel, s.h}, color);
}
void Painter::shadow(Rect r, float radius, float blur, float dy, Color color)
{
    if (r.empty() || nothing(color)) return;
    gfx_rectf s = snapped(c_, r.offset(0, dy));
    gfx_shadow(c_, s, std::min(radius, std::min(s.w, s.h) / 2), blur, color, false);
}
void Painter::focusRing(Rect r, float radius)
{
    // Outside the edge, so that it never hides the control.
    const float width = theme().highContrast ? 3 : 2, gap = 2;
    float grow = width + gap;
    Rect outer = {r.x - grow, r.y - grow, r.w + 2 * grow, r.h + 2 * grow};
    stroke(outer, radius > 0 ? radius + grow : 0, width, theme().focusRing);
}

// --- Text ------------------------------------------------------------------------
void Painter::text(std::string_view s, Rect r, const Font& font, Color color, TextAlign align,
                   bool middleEllipsis)
{
    gfx_font* face = font.face();
    if (!face || s.empty() || r.w <= 0 || nothing(color)) return;
    float y = baselineIn(c_, r, font, face);
    float width = gfx_text_width(face, font.size, s.data(), length(s));
    if (width > r.w + 0.75f) {
        gfx_draw_text_ellipsis(c_, face, font.size, r.x, y, r.w, s.data(), length(s), color,
                               middleEllipsis);
        return;
    }
    float x = align == TextAlign::Center ? r.x + (r.w - width) / 2
            : align == TextAlign::Right ? r.right() - width : r.x;
    gfx_draw_text(c_, face, font.size, x, y, s.data(), length(s), color);
}
float Painter::textAt(std::string_view s, Point baseline, const Font& font, Color color)
{
    gfx_font* face = font.face();
    if (!face || s.empty()) return 0;
    const gfx_matrix& m = matrix(c_);
    float y = upright(m) ? snapY(m, baseline.y) : baseline.y;
    return gfx_draw_text(c_, face, font.size, baseline.x, y, s.data(), length(s), color);
}
float Painter::textBox(std::string_view s, Rect r, const Font& font, Color color, TextAlign align,
                       int maxLines)
{
    gfx_font* face = font.face();
    if (!face || s.empty() || r.w <= 0) return 0;
    // A little slack: rounding of widths must not add a line break.
    float slack = align == TextAlign::Left ? 0.75f : 0;
    return gfx_draw_text_box(c_, face, font.size, {r.x, r.y, r.w + slack, r.h}, s.data(), length(s),
                             color, toGfx(align), font.lineHeight(), maxLines);
}

Size textSize(std::string_view s, const Font& font, float wrapWidth)
{
    gfx_font* face = font.face();
    if (!face) return {0, font.lineHeight()};
    if (wrapWidth <= 0 && s.find('\n') == std::string_view::npos)
        return {gfx_text_width(face, font.size, s.data(), length(s)), font.lineHeight()};
    float limit = wrapWidth > 0 ? wrapWidth + 0.75f : 1e6f;
    gfx_text_line some[32];
    int count = gfx_text_wrap(face, font.size, s.data(), length(s), limit, some, 32);
    float width = 0;
    if (count <= 32) {
        for (int i = 0; i < count; i++) width = std::max(width, some[i].width);
    } else {
        std::vector<gfx_text_line> lines(static_cast<size_t>(count));
        gfx_text_wrap(face, font.size, s.data(), length(s), limit, lines.data(), count);
        for (const gfx_text_line& l : lines) width = std::max(width, l.width);
    }
    if (wrapWidth > 0) width = std::min(width, wrapWidth);
    return {width, static_cast<float>(std::max(count, 1)) * font.lineHeight()};
}

// --- Pictures ------------------------------------------------------------------------
void Painter::icon(const Icon& icon, Rect r, Color tint)
{
    if (!icon || r.empty()) return;
    if (!tint) tint = theme().text;
    const gfx_matrix& m = matrix(c_);
    if (!upright(m)) {
        if (const gfx_svg* svg = iconVector(icon)) gfx_svg_draw(c_, svg, {r.x, r.y, r.w, r.h}, tint);
        return;
    }
    int w = static_cast<int>(std::floor(r.w * m.a + 0.5f)), h = static_cast<int>(std::floor(r.h * m.d + 0.5f));
    if (!visible(r)) return;
    Image image = iconImage(icon, w, h);
    if (!image) {
        // Larger than the cache accepts.
        if (w > 2048 || h > 2048)
            if (const gfx_svg* svg = iconVector(icon)) gfx_svg_draw(c_, svg, {r.x, r.y, r.w, r.h}, tint);
        return;
    }
    gfx_rectf to = {snapX(m, r.x), snapY(m, r.y), static_cast<float>(w) / m.a, static_cast<float>(h) / m.d};
    if (icon.symbol()) gfx_draw_mask(c_, image.surface(), to, tint);
    else gfx_draw_image(c_, image.surface(), nullptr, to, GFX_NEAREST);
}
void Painter::bitmap(const uint32_t* pixels, int width, int height, Rect r)
{
    if (!pixels || width < 1 || height < 1 || r.empty()) return;
    auto to = snapped(c_, r);
    if (!visible({to.x, to.y, to.w, to.h})) return;
    auto src = gfx_surface_wrap(const_cast<uint32_t*>(pixels), width, height, width, true);
    gfx_draw_image(c_, &src, nullptr, to, GFX_NEAREST);
}
void Painter::image(const Image& image, Rect r)
{
    if (!image || r.empty()) return;
    auto to = snapped(c_, r);
    // Smooth shrinking constructs an intermediate bitmap before drawing.
    // Skip that work when the entire destination misses the damage clip.
    if (!visible({to.x, to.y, to.w, to.h})) return;
    gfx_draw_image(c_, image.surface(), nullptr, to, GFX_SMOOTH);
}
void Painter::imageFit(const Image& image, Rect r, float radius)
{
    if (!image || r.empty()) return;
    float iw = static_cast<float>(image.width()), ih = static_cast<float>(image.height());
    float k = std::min(r.w / iw, r.h / ih);
    Rect to = r.centered({iw * k, ih * k});
    if (radius <= 0) return this->image(image, to);
    save();
    clip(to, radius);
    this->image(image, to);
    restore();
}
void Painter::imageFill(const Image& image, Rect r, float radius)
{
    if (!image || r.empty()) return;
    auto to = snapped(c_, r);
    if (!visible({to.x, to.y, to.w, to.h})) return;
    float iw = static_cast<float>(image.width()), ih = static_cast<float>(image.height());
    float k = std::max(r.w / iw, r.h / ih);
    gfx_rectf from = {(iw - r.w / k) / 2, (ih - r.h / k) / 2, r.w / k, r.h / k};
    if (radius > 0) {
        save();
        clip(r, radius);
    }
    gfx_draw_image(c_, image.surface(), &from, to, GFX_SMOOTH);
    if (radius > 0) restore();
}

// --- State ---------------------------------------------------------------------------
void Painter::save() { gfx_save(c_); }
void Painter::restore() { gfx_restore(c_); }
void Painter::clip(Rect r, float radius)
{
    if (r.w <= 0 || r.h <= 0) gfx_clip_rect(c_, {r.x, r.y, 0, 0});
    else if (radius > 0) gfx_clip_rrect(c_, snapped(c_, r), radius);
    else gfx_clip_rect(c_, snapped(c_, r));
}
void Painter::translate(float dx, float dy) { gfx_translate(c_, dx, dy); }
void Painter::scale(float factor) { gfx_scale_by(c_, factor, factor); }
void Painter::opacity(float value) { gfx_set_opacity(c_, value); }

bool Painter::visible(Rect r) const
{
    const gfx_matrix& m = matrix(c_);
    gfx_rect clip = gfx_clip_bounds(c_);
    if (gfx_rect_empty(clip) || r.empty()) return false;
    if (upright(m))
        return m.a * r.x + m.e < clip.x + clip.w && m.a * r.right() + m.e > clip.x &&
               m.d * r.y + m.f < clip.y + clip.h && m.d * r.bottom() + m.f > clip.y;
    float x[4], y[4];
    for (int i = 0; i < 4; i++) {
        float px = i & 1 ? r.right() : r.x, py = i & 2 ? r.bottom() : r.y;
        x[i] = m.a * px + m.c * py + m.e;
        y[i] = m.b * px + m.d * py + m.f;
    }
    auto [x0, x1] = std::minmax({x[0], x[1], x[2], x[3]});
    auto [y0, y1] = std::minmax({y[0], y[1], y[2], y[3]});
    return x0 < static_cast<float>(clip.x + clip.w) && x1 > static_cast<float>(clip.x) &&
           y0 < static_cast<float>(clip.y + clip.h) && y1 > static_cast<float>(clip.y);
}

}  // namespace mk
