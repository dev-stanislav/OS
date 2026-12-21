#include "frame.h"

#include <cmath>

#include "../core/theme.h"

namespace mk {

// Metrics of docs/DESIGN.md, "Windows".
static constexpr float lampSize = 20, lampGap = 2, lampsLeft = 10, toolsLeft = 92, toolsMargin = 10;

// --- Title bar ---------------------------------------------------------------------
TitleBar::TitleBar(Window::Private* d) : d_(d)
{
    left = add<HStack>(4);
    center = add<HStack>(4);
    right = add<HStack>(8);
    name = "titlebar";
}

int TitleBar::lampCount() const
{
    switch (d_->options.style) {
    case WindowStyle::Dialog: return 1;
    case WindowStyle::Borderless: return 0;
    default: return 3;
    }
}
bool TitleBar::lampAvailable(int i) const
{
    return i == 0 ? (d_->flags & LUMA_WF_CLOSABLE) : i == 1 ? (d_->flags & LUMA_WF_MINIMIZABLE)
                                                            : (d_->flags & LUMA_WF_ZOOMABLE);
}
Rect TitleBar::lampRect(int i) const
{
    return {lampsLeft + static_cast<float>(i) * (lampSize + lampGap), (d_->barHeight() - 1 - lampSize) / 2, lampSize, lampSize};
}
int TitleBar::lampAt(Point p) const
{
    for (int i = 0; i < lampCount(); i++)
        if (lampRect(i).contains(p)) return i;
    return -1;
}

bool TitleBar::hitTest(Point p) const
{
    if (!bounds().contains(p)) return false;
    // Floating buttons: the content below keeps the rest of the strip.
    return d_->options.style != WindowStyle::FullContent || lampAt(p) >= 0;
}

void TitleBar::arrange()
{
    float height = bounds().h - 1;
    float start = lampCount() == 3 ? toolsLeft : lampCount() == 1 ? 44 : toolsMargin;
    float end = bounds().w - toolsMargin;
    auto natural = [&](View* v) { return v->children().empty() ? Size{} : v->measured({1e6f, height}); };
    Size l = natural(left), r = natural(right), c = natural(center);
    float rightWidth = std::min(r.w, std::max(0.0f, end - start));
    right->setFrame({end - rightWidth, 0, rightWidth, height});
    end -= rightWidth + (rightWidth > 0 ? 8 : 0);
    float leftWidth = std::min(l.w, std::max(0.0f, end - start));
    left->setFrame({start, 0, leftWidth, height});
    start += leftWidth + (leftWidth > 0 ? 8 : 0);
    float width = center->children().empty() ? 0 : std::min(std::max(c.w, 0.0f), std::max(0.0f, end - start));
    float x = std::clamp((bounds().w - width) / 2, start, std::max(start, end - width));
    // A growing child (an address field) gets all the room between the sides.
    for (const auto& child : center->children())
        if (child->visible() && child->layout.grow > 0) x = start, width = std::max(0.0f, end - start);
    center->setFrame({x, 0, width, height});
}

void TitleBar::paintLamp(Painter& p, int i) const
{
    const Theme& t = theme();
    Rect box = lampRect(i);
    Point c = box.center();
    bool available = lampAvailable(i);
    gfx_canvas* g = p.canvas();
    if (!group_ || !available) {
        Color color = d_->active && available ? t.textSecondary : t.textDisabled;
        if (i == 2) {
            p.circle(c, 6, color);
            return;
        }
        gfx_path* path = gfx_path_create();
        if (!path) return;
        gfx_path_ellipse(path, {c.x - 5.25f, c.y - 5.25f, 10.5f, 10.5f});
        gfx_paint paint = gfx_paint_color(color);
        gfx_stroke_path(g, path, &paint, 1.5f, GFX_CAP_BUTT, GFX_JOIN_ROUND);
        if (i == 1) {
            gfx_path_reset(path);
            gfx_path_move(path, c.x + 5.25f, c.y);
            gfx_path_arc(path, c.x, c.y, 5.25f, 0, 3.14159265f);
            gfx_path_close(path);
            gfx_fill_path(g, path, &paint, GFX_NONZERO);
        }
        gfx_path_destroy(path);
        if (i == 0 && d_->modified) p.circle(c, 2, color);
        return;
    }
    bool lit = hot_ == i;
    Color fill = !lit ? t.track : i == 0 ? t.dangerFill : t.lumen;
    Color ink = !lit ? t.textSecondary : i == 0 ? t.onAccent : t.onLumen;
    if (lit && pressed_ == i) fill = gfx_mix(fill, 0xff000000, 0.12f);
    p.circle(c, 8, fill);
    static const char* const symbols[] = {
        "M7.25 7.25l5.5 5.5M12.75 7.25l-5.5 5.5", "M6.5 10h7",
        "M10.75 6.5h2.75v2.75M9.25 13.5H6.5v-2.75M13.25 6.75l-2.5 2.5M6.75 13.25l2.5-2.5",
        // Zoomed or full screen: the corners point inwards.
        "M13.25 9.25h-2.5v-2.5M6.75 10.75h2.5v2.5M13.5 6.5l-2.75 2.75M6.5 13.5l2.75-2.75"};
    bool restore = i == 2 && (d_->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN));
    gfx_path* path = gfx_path_create();
    if (!path) return;
    if (gfx_path_svg(path, symbols[restore ? 3 : i])) {
        p.save();
        p.translate(box.x, box.y);
        gfx_paint paint = gfx_paint_color(ink);
        gfx_stroke_path(g, path, &paint, 1.5f, GFX_CAP_ROUND, GFX_JOIN_ROUND);
        p.restore();
    }
    gfx_path_destroy(path);
}

void TitleBar::paint(Painter& p)
{
    const Theme& t = theme();
    WindowStyle style = d_->options.style;
    if (style != WindowStyle::FullContent) {
        p.fill(bounds(), d_->active ? t.toolbar : t.toolbarInactive);
        p.hline(0, bounds().h - 1 / layoutScale, bounds().w, t.separator);
        const std::string& title = d_->options.title;
        if (center->children().empty() && !title.empty()) {
            float low = left->children().empty() ? left->frame().x - (lampCount() == 3 ? 10 : 0) : left->frame().right() + 8;
            float high = right->children().empty() ? bounds().w - low : right->frame().x - 8;
            std::string note = d_->subtitle.empty() ? "" : " \u2013 " + d_->subtitle;
            if (d_->modified) note += std::string(" \u2013 ") + tr("Edited");
            Color color = d_->active ? t.text : t.textTertiary;
            float noteWidth = note.empty() ? 0 : t.body.width(note);
            float nameWidth = std::min(t.bodyStrong.width(title), std::max(0.0f, high - low - noteWidth));
            if (nameWidth < 40 && noteWidth > 0) noteWidth = 0, nameWidth = std::min(t.bodyStrong.width(title), high - low);
            float width = nameWidth + noteWidth;
            float x = std::max(low, std::min((bounds().w - width) / 2, high - width));
            Rect line = {x, 0, nameWidth, bounds().h - 1};
            p.text(title, line, t.bodyStrong, color);
            if (noteWidth > 0) p.text(note, {x + nameWidth, 0, noteWidth + 1, line.h}, t.body, t.textTertiary);
        }
    }
    for (int i = 0; i < lampCount(); i++) paintLamp(p, i);
}

bool TitleBar::mouseDown(const MouseEvent& e)
{
    int lamp = lampAt(e.pos);
    if (e.button == 1 && lamp >= 0) {
        if (!lampAvailable(lamp)) return true;
        hot_ = pressed_ = lamp;
        invalidate();
        return true;
    }
    return false;                               // the frame moves the window
}
void TitleBar::mouseDrag(const MouseEvent& e)
{
    int hot = lampAt(e.pos) == pressed_ ? pressed_ : -1;
    if (pressed_ < 0 || hot == hot_) return;
    hot_ = hot;
    invalidate();
}
void TitleBar::mouseUp(const MouseEvent& e)
{
    int lamp = pressed_;
    pressed_ = -1;
    hot_ = lampAt(e.pos);
    group_ = hot_ >= 0;
    invalidate();
    if (lamp < 0 || hot_ != lamp) return;
    if (lamp == 0) d_->window->close();
    else if (lamp == 1) d_->window->minimize();
    else if (d_->state & LUMA_STATE_FULLSCREEN) d_->window->toggleFullscreen();
    else d_->window->toggleZoom();
}
static const char* const lampNames[] = {"Close", "Minimise", "Maximise"};
std::vector<View::Part> TitleBar::accessibleParts() const
{
    std::vector<Part> parts;
    for (int i = 0; i < lampCount(); i++) parts.push_back({"button", tr(lampNames[i]), lampRect(i), false, lampAvailable(i)});
    return parts;
}
void TitleBar::mouseMove(const MouseEvent& e)
{
    int hot = lampAt(e.pos);
    if (hot != hot_) tooltip = hot >= 0 && lampAvailable(hot) ? tr(lampNames[hot]) : "";
    // The strip between the buttons belongs to them.
    Rect first = lampRect(0), last = lampRect(std::max(0, lampCount() - 1));
    bool group = lampCount() && Rect{first.x, first.y, last.right() - first.x, first.h}.contains(e.pos);
    if (hot == hot_ && group == group_) return;
    hot_ = hot;
    group_ = group;
    invalidate();
}
void TitleBar::mouseLeave()
{
    if (hot_ < 0 && !group_) return;
    hot_ = -1;
    group_ = false;
    tooltip.clear();
    invalidate();
}

// --- Frame -----------------------------------------------------------------------------
WindowFrame::WindowFrame(Window::Private* d) : d_(d) {}

void WindowFrame::arrange()
{
    float bar = d_->barHeight();
    d_->titleBar->setVisible(bar > 0 && d_->options.style != WindowStyle::Borderless);
    float top = d_->options.style == WindowStyle::FullContent ? 0 : bar;
    d_->contentHost->setFrame({0, top, bounds().w, bounds().h - top});
    if (bar > 0) d_->titleBar->setFrame({0, 0, bounds().w, bar});
}

void WindowFrame::paint(Painter& p)
{
    const Theme& t = theme();
    if (d_->popup() && d_->kind == LUMA_KIND_POPUP) {
        if (t.reduceTransparency || d_->solid || !d_->connected()) p.fill(bounds(), d_->radius, t.menu);
        return;
    }
    if (!d_->drawsBackground) return;
    float side = std::min(d_->sidebarWidth, bounds().w);
    float top = d_->options.style == WindowStyle::FullContent ? 0 : d_->barHeight();
    p.fill({side, top, bounds().w - side, bounds().h - top}, t.window);
    if (side > 0 && (!d_->translucentSidebar() || d_->solid)) p.fill({0, top, side, bounds().h - top}, t.sidebar);
    if (side > 0) p.vline(side - 1 / layoutScale, top, bounds().h - top, t.separator);
}
void WindowFrame::paintOver(Painter& p)
{
    const Theme& t = theme();
    if (!d_->popup() && !d_->drawsBackground) return;
    if (d_->kind == LUMA_KIND_TOOLTIP) return;
    bool full = d_->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED);
    // In the dark theme floating surfaces catch the light on their edge.
    if (t.highContrast) p.stroke(bounds(), full ? 0 : d_->radius, 1, t.text);
    else if (t.dark && !full) p.stroke(bounds(), d_->radius, 1, 0x1fffffff);
}

uint32_t WindowFrame::edgesAt(Point p) const
{
    if (!(d_->flags & LUMA_WF_RESIZABLE) ||
        (d_->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN)))
        return 0;
    const float edge = 3, corner = 14;
    float w = bounds().w, h = bounds().h;
    bool x = p.x < edge || p.x >= w - edge, y = p.y < edge || p.y >= h - edge;
    if (!x && !y) return 0;
    uint32_t edges = 0;
    if (p.x < edge || (y && p.x < corner)) edges |= LUMA_EDGE_LEFT;
    else if (p.x >= w - edge || (y && p.x >= w - corner)) edges |= LUMA_EDGE_RIGHT;
    if (p.y < edge || (x && p.y < corner)) edges |= LUMA_EDGE_TOP;
    else if (p.y >= h - edge || (x && p.y >= h - corner)) edges |= LUMA_EDGE_BOTTOM;
    return edges;
}
bool WindowFrame::interceptsAt(Point p) const { return edgesAt(p) != 0; }
Cursor WindowFrame::cursorAt(Point p)
{
    switch (edgesAt(p)) {
    case 0: return Cursor::Arrow;
    case LUMA_EDGE_LEFT: case LUMA_EDGE_RIGHT: return Cursor::ResizeEW;
    case LUMA_EDGE_TOP: case LUMA_EDGE_BOTTOM: return Cursor::ResizeNS;
    case LUMA_EDGE_LEFT | LUMA_EDGE_TOP: case LUMA_EDGE_RIGHT | LUMA_EDGE_BOTTOM: return Cursor::ResizeNWSE;
    default: return Cursor::ResizeNESW;
    }
}

bool WindowFrame::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    if (uint32_t edges = edgesAt(e.pos)) {
        d_->startMove(edges);
        return true;
    }
    float bar = d_->barHeight();
    if (d_->kind == LUMA_KIND_DIALOG && d_->options.style == WindowStyle::Borderless) {
        d_->startMove(0);                       // alerts have no title bar
        return true;
    }
    if (d_->popup() || !d_->drawsBackground || e.pos.y >= bar) return false;
    // Nobody wanted the click in the title bar: move the window.
    if (e.clicks == 2 && (d_->flags & LUMA_WF_ZOOMABLE)) d_->window->toggleZoom();
    else if (!(d_->state & LUMA_STATE_FULLSCREEN)) d_->startMove(0);
    return true;
}

}  // namespace mk
