#include "studio.h"
#include <cmath>

namespace paint
{
namespace
{
constexpr Color palette[] = {0xff192239, 0xff828b99, 0xffffffff, 0xffee4248, 0xfffe8a25, 0xffffcd29,
                             0xff39b763, 0xff1cc6ba, 0xff49baff, 0xff1677ed, 0xff8658e9, 0xffec529f};
constexpr const char* titles[] = {"Пензель  B", "Гумка  E", "Заливка  F", "Піпетка  I", "Текст  T",
                                  "Лінія  L", "Прямокутник  R", "Еліпс  O", "Виділити  S"};
constexpr const char* icons[] = {"symbols/pen", "symbols/eraser", "symbols/fill", "symbols/eyedropper",
                                 "symbols/text", "", "", "", "symbols/select-all"};
enum Control { Minus = Count, Diameter, Plus, FirstColor, Custom = FirstColor + 12,
               ZoomOut, ZoomFit, ZoomIn, Total };

void oval(Painter& p, Rect r, float width, Color c)
{
    auto* path = gfx_path_create();
    if (!path) return;
    auto ink = gfx_paint_color(c);
    gfx_path_ellipse(path, {r.x, r.y, r.w, r.h});
    gfx_stroke_path(p.canvas(), path, &ink, width, GFX_CAP_ROUND, GFX_JOIN_ROUND);
    gfx_path_destroy(path);
}
Rect box(Point a, Point b)
{
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::abs(a.x - b.x), std::abs(a.y - b.y)};
}
bool inside(gfx_rect r, Point pt)
{
    return pt.x >= r.x && pt.y >= r.y && pt.x < r.x + r.w && pt.y < r.y + r.h;
}
}

float Studio::controlsHeight() const { return bounds().w < 858 ? 98 : 58; }
Rect Studio::work() const
{
    float top = controlsHeight();
    return {0, top, bounds().w, std::max(0.f, bounds().h - top - 34)};
}
float Studio::factor() const
{
    if (zoom) return zoom;
    auto r = work().inset(16);
    if (r.empty() || !doc.image()) return 1;
    return std::min({1.f, r.w / doc.width(), r.h / doc.height()});
}
Rect Studio::display() const
{
    auto c = work().center();
    float w = doc.width() * factor(), h = doc.height() * factor();
    return {std::round(c.x + pan.x - w / 2), std::round(c.y + pan.y - h / 2), w, h};
}
void Studio::constrain()
{
    auto r = display(), visible = work().inset(16);
    float x = std::max(0.f, (r.w - visible.w) / 2);
    float y = std::max(0.f, (r.h - visible.h) / 2);
    pan.x = std::clamp(pan.x, -x, x);
    pan.y = std::clamp(pan.y, -y, y);
}
void Studio::magnify(int direction, Point around)
{
    if (!direction) {
        zoom = 0;
        pan = {};
    } else {
        float before = factor();
        zoom = std::clamp(before * (direction > 0 ? 1.5f : 1.f / 1.5f), .025f, 20.f);
        auto c = work().center();
        pan.x += (around.x - c.x - pan.x) * (1 - zoom / before);
        pan.y += (around.y - c.y - pan.y) * (1 - zoom / before);
    }
    constrain();
    invalidate();
}
Point Studio::position(Point p) const
{
    auto r = display();
    return {std::clamp(std::floor((p.x - r.x) / factor()), 0.f, float(doc.width() - 1)),
            std::clamp(std::floor((p.y - r.y) / factor()), 0.f, float(doc.height() - 1))};
}

Rect Studio::control(int i) const
{
    bool narrow = controlsHeight() > 60;
    float w = bounds().w;
    if (i < Count) return {13.f + i * 39, 10, 36, 36};
    if (i < FirstColor) {
        float left = narrow ? w - 127 : 378;
        if (i == Minus) return {left, 12, 30, 32};
        if (i == Diameter) return {left + 30, 12, 48, 32};
        return {left + 78, 12, 30, 32};
    }
    if (i <= Custom) {
        float first = narrow ? 14 : 500;
        float step = std::min(33.f, (w - first - 14) / 13);
        first += (w - first - 14 - step * 13) / 2;
        return {first + (i - FirstColor) * step, narrow ? 54.f : 11.f, step, 34};
    }
    float y = bounds().h - 31;
    if (i == ZoomFit) return {w - 109, y, 64, 28};
    return {w - (i == ZoomOut ? 144 : 41), y, 30, 28};
}
int Studio::hit(Point p) const
{
    if (work().contains(p)) return -1;
    for (int i = 0; i < Total; i++)
        if (control(i).contains(p)) return i;
    return -1;
}
void Studio::chooseTool(Tool t)
{
    if (drawing || !place()) return;
    tool = t;
    update();
}
void Studio::apply(int i)
{
    if (i < 0) return;
    if (i < Count) return chooseTool(Tool(i));
    if (i == Minus) size = std::max(1, size - (size > 16 ? 4 : 1));
    if (i == Plus) size = std::min(96, size + (size >= 16 ? 4 : 1));
    if (i == Diameter) {
        Menu m;
        for (int n : {1, 2, 4, 7, 10, 16, 24, 36, 48, 72, 96})
            m.items.emplace_back(std::to_string(n) + " px", [this, n] { size = n; invalidate(); });
        m.popupBelow(this, control(i));
    }
    if (i >= FirstColor && i < Custom) {
        color = palette[i - FirstColor];
        if (tool == Erase || tool == Picker) tool = Pen;
    }
    if (i == Custom) colors();
    if (i >= ZoomOut) magnify(i - ZoomFit, work().center());
    invalidate();
}

void Studio::drawControls(Painter& p)
{
    auto& t = theme();
    auto b = bounds();
    p.fill({0, 0, b.w, controlsHeight()}, t.content);
    p.hline(0, controlsHeight() - 1, b.w, t.separator);
    p.fill({0, b.h - 34, b.w, 34}, t.content);
    p.hline(0, b.h - 34, b.w, t.separator);
    p.fill({control(Minus).x, 12, 108, 32}, 15, t.track);
    for (int i = 0; i < Total; i++) {
        auto r = control(i);
        Color ink = t.text;
        if (i == tool) {
            p.fill(r, 11, t.accent);
            ink = t.onAccent;
        } else if (hover == i) p.fill(r, 10, t.hover);
        if (i == Line) {
            p.line({r.x + 10, r.y + 26}, {r.x + 26, r.y + 10}, 2, ink);
        } else if (i == Box) {
            p.stroke(r.inset({8, 10}), 2, 2, ink);
        } else if (i == Oval) {
            oval(p, r.inset({9, 10}), 2, ink);
        } else if (i < Count) {
            p.icon(icons[i], r.inset(8), ink);
        } else if (i == Diameter) {
            p.text(std::to_string(size) + " px", r, t.caption, ink, TextAlign::Center);
        } else if (i == Minus || i == Plus || i == ZoomIn || i == ZoomOut) {
            p.icon(i == Minus || i == ZoomOut ? "symbols/minus" : "symbols/plus", r.centered({15, 15}), ink);
        } else if (i < Custom) {
            Color c = palette[i - FirstColor];
            if (color == c) p.circle(r.center(), 13, t.accent);
            p.circle(r.center(), 11.2f, color == c ? t.content : t.separatorStrong);
            p.circle(r.center(), 10, c);
            if (color == c) {
                Color check = i == FirstColor + 2 || i == FirstColor + 5 ? 0xff182337 : 0xffffffff;
                p.icon("symbols/check", r.centered({13, 13}), check);
            }
        } else if (i == Custom) {
            p.icon("symbols/palette", r.centered({20, 20}), ink);
            p.circle({r.right() - 5, r.bottom() - 6}, 5, t.content);
            p.circle({r.right() - 5, r.bottom() - 6}, 4, color);
        } else {
            p.text(base::format("%.0f%%", factor() * 100.), r, t.caption, ink, TextAlign::Center);
        }
    }
    auto status = Rect{16, b.h - 34, b.w - 172, 34};
    auto active = hover >= 0 && hover < Count ? hover : int(tool);
    string tip = titles[active];
    if (hover == Custom) tip = "Власний колір";
    if (hover == ZoomFit) tip = "Умістити у вікні";
    if (!gfx_rect_empty(selection)) {
        tip = base::format("%d × %d", selection.w, selection.h);
        tip += floating ? "    Enter — застосувати    Esc — скасувати" : "    Ctrl+Shift+X — обрізати";
    } else if (b.w > 670 && work().contains(pointer) && display().contains(pointer)) {
        auto pt = position(pointer);
        tip += base::format("    ·    x %d   y %d", int(pt.x), int(pt.y));
    }
    p.text(base::format("%d × %d px", doc.width(), doc.height()), status, t.bodyStrong, t.text);
    p.text(tip, status.inset({128, 0, 0, 0}), t.caption, t.textSecondary);
}

void Studio::shape(Painter& p, Point a, Point b)
{
    auto r = box(a, b);
    if (tool == Line || r.empty()) {
        p.line({a.x + .5f, a.y + .5f}, {b.x + .5f, b.y + .5f}, size, color);
        p.circle({a.x + .5f, a.y + .5f}, size * .5f, color);
        p.circle({b.x + .5f, b.y + .5f}, size * .5f, color);
    } else if (tool == Box) {
        p.stroke(r, 0, size, color);
    } else if (tool == Oval) {
        oval(p, r, size, color);
    }
}
void Studio::brush(Point a, Point b)
{
    gfx_canvas canvas;
    gfx_canvas_init(&canvas, doc.surface());
    Color ink = tool == Erase ? 0xffffffff : color;
    gfx_line(&canvas, a.x + .5f, a.y + .5f, b.x + .5f, b.y + .5f, size, ink);
    gfx_fill_circle(&canvas, b.x + .5f, b.y + .5f, size * .5f, ink);
    auto r = display();
    float f = factor();
    Rect dirty = box(a, b);
    invalidate({r.x + (dirty.x - size) * f - 2, r.y + (dirty.y - size) * f - 2,
                (dirty.w + size * 2) * f + 4, (dirty.h + size * 2) * f + 4});
}
void Studio::drawCanvas(Painter& p)
{
    auto viewport = work();
    p.fill(viewport, theme().dark ? 0xff20232a : 0xffe4e9f1);
    if (!doc.image()) return;
    auto r = display();
    p.save();
    p.clip(viewport);
    if (r.w < viewport.w + 64 && r.h < viewport.h + 64) p.shadow(r, 0, 13, 3, 0x33151e39);
    p.clip(r);
    p.fill(r, 0xffffffff);
    gfx_draw_image(p.canvas(), doc.image(), nullptr, {r.x, r.y, r.w, r.h}, factor() >= 2 ? GFX_NEAREST : GFX_BILINEAR);
    if (drawing && tool >= Line && tool <= Oval) {
        p.save();
        p.translate(r.x, r.y);
        p.scale(factor());
        shape(p, start, last);
        p.restore();
    }
    auto screen = [this, r](gfx_rect region) {
        return Rect{r.x + region.x * factor(), r.y + region.y * factor(), region.w * factor(), region.h * factor()};
    };
    if (!gfx_rect_empty(selection)) {
        auto rect = screen(selection);
        if (!gfx_rect_empty(origin)) p.fill(screen(origin), 0xffffffff);
        if (floating) p.image(floating, rect);
        p.stroke(rect, 0, 3, 0xd8ffffff);
        p.stroke(rect.inset(1), 0, 1, 0xff006ee0);
        for (float x : {rect.x, rect.right()})
            for (float y : {rect.y, rect.bottom()}) {
                p.circle({x, y}, 4, 0xff006ee0);
                p.circle({x, y}, 2.5f, 0xffffffff);
            }
    }
    p.restore();
}

void Studio::paint(Painter& p)
{
    drawCanvas(p);
    drawControls(p);
}

void Studio::addText(Point at)
{
    askText(host, "Текст на зображенні", "Підпис", "", [this, at](bool ok, const string& text) {
        if (!ok || text.empty()) return;
        if (!doc.begin()) return problem();
        gfx_canvas canvas;
        gfx_canvas_init(&canvas, doc.surface());
        Painter p(&canvas);
        Font font{float(std::max(12, size * 3)), Weight::SemiBold};
        p.textAt(text, {at.x, at.y + font.ascent()}, font, color);
        update();
    });
}
Cursor Studio::cursorAt(Point p)
{
    if (hit(p) >= 0) return Cursor::Hand;
    if (panning) return Cursor::Grabbing;
    if (!work().contains(p) || !display().contains(p)) return Cursor::Arrow;
    if (tool == Select && inside(selection, position(p))) return Cursor::Move;
    return tool == Text ? Cursor::Text : Cursor::Crosshair;
}
bool Studio::mouseDown(const MouseEvent& e)
{
    if (e.button == 3 && work().contains(e.pos)) {
        panning = true;
        anchor = e.pos;
        return true;
    }
    if (e.button != 1 || !doc.image()) return false;
    int i = hit(e.pos);
    if (i >= 0) {
        apply(i);
        return true;
    }
    if (!work().contains(e.pos)) return false;
    if (!display().contains(e.pos)) {
        if (place()) update();
        return true;
    }
    auto at = position(e.pos);
    if (tool == Select && inside(selection, at)) {
        moving = true;
        anchor = {at.x - selection.x, at.y - selection.y};
        return true;
    }
    if (!place()) return true;
    start = last = at;
    if (tool == Picker) {
        color = doc.pixel(int(at.x), int(at.y)) | 0xff000000;
        tool = Pen;
    } else if (tool == Bucket) {
        if (!doc.flood(int(at.x), int(at.y), color)) problem();
    } else if (tool == Text) {
        addText(at);
    } else if (tool == Pen || tool == Erase) {
        if (doc.begin()) {
            drawing = true;
            brush(at, at);
        } else problem();
    } else {
        drawing = true;
    }
    update();
    return true;
}
void Studio::mouseDrag(const MouseEvent& e)
{
    pointer = e.pos;
    if (panning) {
        pan.x += e.pos.x - anchor.x;
        pan.y += e.pos.y - anchor.y;
        anchor = e.pos;
        constrain();
        invalidate();
        return;
    }
    if (!moving && !drawing) return;
    Point at = position(e.pos);
    if (moving) {
        int x = std::clamp(int(at.x - anchor.x), std::min(0, doc.width() - selection.w),
                           std::max(0, doc.width() - selection.w));
        int y = std::clamp(int(at.y - anchor.y), std::min(0, doc.height() - selection.h),
                           std::max(0, doc.height() - selection.h));
        if (x == selection.x && y == selection.y) return;
        if (!floating) {
            floating = extract();
            if (!floating) {
                moving = false;
                return problem();
            }
            origin = selection;
        }
        selection.x = x;
        selection.y = y;
        invalidate();
        return;
    }
    if (tool == Pen || tool == Erase) {
        brush(last, at);
        invalidate({0, bounds().h - 34, bounds().w, 34});
    } else {
        if (tool == Select) {
            auto r = box(start, at);
            selection = {int(r.x), int(r.y), int(r.w + 1), int(r.h + 1)};
        }
        invalidate();
    }
    last = at;
}
void Studio::mouseUp(const MouseEvent& e)
{
    if (!drawing && !panning && !moving) return;
    mouseDrag(e);
    if (drawing && tool >= Line && tool <= Oval) {
        if (doc.begin()) {
            gfx_canvas c;
            gfx_canvas_init(&c, doc.surface());
            Painter p(&c);
            shape(p, start, last);
        } else problem();
    }
    drawing = panning = moving = false;
    update();
}
void Studio::mouseMove(const MouseEvent& e)
{
    pointer = e.pos;
    int h = hit(pointer);
    if (hover != h) {
        hover = h;
        invalidate({0, 0, bounds().w, controlsHeight()});
    }
    invalidate({0, bounds().h - 34, bounds().w, 34});
}
void Studio::mouseLeave()
{
    hover = -1;
    pointer = {-1, -1};
    invalidate();
}
bool Studio::keyDown(const KeyEvent& e)
{
    if (e.is(KEY_ESC)) {
        if (drawing && (tool == Pen || tool == Erase)) doc.undo();
        drawing = panning = false;
        resetSelection();
        update();
        return true;
    }
    if (drawing || !e.mods.none()) return false;
    if (e.code == KEY_ENTER && !gfx_rect_empty(selection)) {
        if (place()) update();
        return true;
    }
    if (e.code == KEY_LEFTBRACE || e.code == KEY_RIGHTBRACE) {
        apply(e.code == KEY_LEFTBRACE ? Minus : Plus);
        return true;
    }
    constexpr int keys[] = {KEY_B, KEY_E, KEY_F, KEY_I, KEY_T, KEY_L, KEY_R, KEY_O, KEY_S};
    for (int i = 0; i < Count; i++)
        if (keys[i] == e.code) {
            chooseTool(Tool(i));
            return true;
        }
    return false;
}
bool Studio::scroll(const ScrollEvent& e)
{
    if (!work().contains(e.pos)) return false;
    if (e.mods.ctrl) magnify(e.dy < 0 ? 1 : -1, e.pos);
    else {
        pan.x -= e.mods.shift ? e.dy : e.dx;
        if (!e.mods.shift) pan.y -= e.dy;
        constrain();
        invalidate();
    }
    return true;
}
}  // namespace paint
