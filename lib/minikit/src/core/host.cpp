#include "host.h"

#include <cmath>

#include "theme.h"

namespace mk {

WindowPrivate::~WindowPrivate()
{
    if (root) {
        forget(root.get());
        root->detachTree();
    }
}

void WindowPrivate::setRoot(std::unique_ptr<View> view)
{
    root = std::move(view);
    root->window_ = window;
    root->attachTree();
    layoutNeeded = true;
    damageAll();
}

// --- Frame ----------------------------------------------------------------------------
gfx_rect WindowPrivate::pixels() const
{
    return {0, 0, static_cast<int>(size.w * layoutScale + 0.5f), static_cast<int>(size.h * layoutScale + 0.5f)};
}
void WindowPrivate::setSize(Size s)
{
    if (s.w == size.w && s.h == size.h) return;
    size = s;
    layoutNeeded = true;
    damageAll();
}
void WindowPrivate::addDamage(Rect r)
{
    if (r.empty()) return;
    // Far outside values would overflow an int.
    auto low = [](float v) { return static_cast<int>(std::floor(std::clamp(v * layoutScale + 0.01f, -1e6f, 1e6f))); };
    auto high = [](float v) { return static_cast<int>(std::ceil(std::clamp(v * layoutScale - 0.01f, -1e6f, 1e6f))); };
    int x0 = low(r.x), y0 = low(r.y), x1 = high(r.right()), y1 = high(r.bottom());
    gfx_rect d = gfx_rect_intersect({x0, y0, x1 - x0, y1 - y0}, pixels());
    if (gfx_rect_empty(d)) return;
    gfx_region_add(&damage, d);
    wake();
}
void WindowPrivate::damageAll()
{
    gfx_region_clear(&damage);
    gfx_rect all = pixels();
    if (!gfx_rect_empty(all)) gfx_region_add(&damage, all);
    wake();
}

void WindowPrivate::layout()
{
    if (!root) return;
    // arrange() may discover new sizes; that settles after a round or two.
    for (int i = 0; layoutNeeded && i < 4; i++) {
        layoutNeeded = false;
        root->setFrame({0, 0, size.w, size.h});
    }
    if (layoutNeeded) wake();
    if (pointerInside && !capture) updateHover();
}

void WindowPrivate::paint(gfx_surface* target, gfx_rect clip)
{
    if (!root) return;
    gfx_canvas canvas;
    gfx_canvas_init(&canvas, target);
    gfx_clip_rect(&canvas, {static_cast<float>(clip.x), static_cast<float>(clip.y),
                            static_cast<float>(clip.w), static_cast<float>(clip.h)});
    gfx_scale_by(&canvas, layoutScale, layoutScale);
    Painter painter(&canvas);
    paintTree(root.get(), painter);
    gfx_canvas_finish(&canvas);
}

void WindowPrivate::paintTree(View* v, Painter& p)
{
    if (!v->visible_ || v->opacity_ <= 0) return;
    gfx_canvas* c = p.canvas();
    const int depth = c->depth;
    const gfx_matrix matrix = c->state[depth].matrix;
    const float opacity = c->state[depth].opacity;
    gfx_translate(c, v->frame_.x, v->frame_.y);
    if (v->opacity_ < 1) gfx_set_opacity(c, v->opacity_);

    bool seen = p.visible({-16, -16, v->frame_.w + 32, v->frame_.h + 32});
    if (seen || !v->clips) {
        // Only clipping uses the state stack, so the depth of the tree is unlimited.
        if (v->clips) {
            gfx_save(c);
            p.clip(v->bounds());
        }
        const int inner = c->depth;
        const gfx_matrix local = c->state[inner].matrix;
        const float localOpacity = c->state[inner].opacity;
        auto reset = [&] {              // whatever paint() left behind
            while (c->depth > inner) gfx_restore(c);
            c->state[inner].matrix = local;
            c->state[inner].opacity = localOpacity;
        };
        if (seen) {
            v->paint(p);
            reset();
        }
        for (const auto& child : v->children_) paintTree(child.get(), p);
        if (seen) {
            v->paintOver(p);
            reset();
        }
        while (c->depth > depth) gfx_restore(c);
    }
    c->state[depth].matrix = matrix;
    c->state[depth].opacity = opacity;
}

// --- Focus --------------------------------------------------------------------------------
bool WindowPrivate::inside(const View* view, const View* subtree)
{
    for (; view; view = view->parent_)
        if (view == subtree) return true;
    return false;
}

void WindowPrivate::forget(View* subtree)
{
    if (inside(focus, subtree)) {
        View* old = focus;
        focus = nullptr;
        if (active) old->focusChanged(false);
    }
    if (inside(capture, subtree)) capture = nullptr;
    if (inside(dropView, subtree)) dropView = nullptr;
    for (size_t i = 0; i < hoverPath.size(); i++)
        if (inside(hoverPath[i], subtree)) {
            for (size_t k = i; k < hoverPath.size(); k++) hoverPath[k]->hovered_ = false;
            hoverPath.resize(i);
            hoverChanged();
        }
}

void WindowPrivate::setFocus(View* view)
{
    if (view == focus) return;
    if (view) {
        if (!inside(view, root.get()) || !view->enabled()) return;
        for (View* v = view; v; v = v->parent_)
            if (!v->visible_) return;
    }
    EventLoop::Scope scope;
    ViewRef old(focus), now(view);
    focus = view;
    if (old && active) old->focusChanged(false);
    if (now && focus == view && active) view->focusChanged(true);
    if (now && focus == view && view) view->reveal(view->bounds());
}

void WindowPrivate::setActive(bool on)
{
    if (on == active) return;
    EventLoop::Scope scope;
    active = on;
    ViewRef v(focus);
    if (v) v->focusChanged(on);
}

std::vector<View*> WindowPrivate::focusOrder() const
{
    std::vector<View*> order;
    auto walk = [&order](auto& self, View* v) -> void {
        if (!v->visible_ || !v->enabled_) return;
        if (v->focusable && v->frame_.w > 0 && v->frame_.h > 0) order.push_back(v);
        for (const auto& c : v->children_) self(self, c.get());
    };
    if (root) walk(walk, root.get());
    return order;
}

void WindowPrivate::moveFocus(bool forward)
{
    std::vector<View*> order = focusOrder();
    if (order.empty()) return;
    size_t n = order.size(), at = n;
    for (size_t i = 0; i < n; i++)
        if (order[i] == focus) at = i;
    size_t next = at == n ? (forward ? 0 : n - 1) : (at + (forward ? 1 : n - 1)) % n;
    keyboardUsed = true;
    if (order[next] == focus) focus->invalidate();
    setFocus(order[next]);
}

bool WindowPrivate::moveFocus(int arrowKey)
{
    if (!focus) return false;
    Rect from = focus->frameInWindow();
    Point a = from.center();
    View* best = nullptr;
    float bestScore = 1e9f;
    for (View* v : focusOrder()) {
        if (v == focus) continue;
        Rect to = v->frameInWindow();
        Point b = to.center();
        float dx = b.x - a.x, dy = b.y - a.y, along, across;
        bool overlap;
        if (arrowKey == KEY_LEFT || arrowKey == KEY_RIGHT) {
            along = arrowKey == KEY_LEFT ? -dx : dx;
            across = std::fabs(dy);
            overlap = to.y < from.bottom() && from.y < to.bottom();
        } else {
            along = arrowKey == KEY_UP ? -dy : dy;
            across = std::fabs(dx);
            overlap = to.x < from.right() && from.x < to.right();
        }
        if (along < 2 || !overlap) continue;
        float score = along + across * 2;
        if (score < bestScore) bestScore = score, best = v;
    }
    if (!best) return false;
    keyboardUsed = true;
    setFocus(best);
    return true;
}

// --- Pointer ----------------------------------------------------------------------------------
View* WindowPrivate::hit(Point p) const
{
    auto find = [](auto& self, View* v, Point at) -> View* {
        if (!v->visible_ || v->opacity_ <= 0) return nullptr;
        Point local = {at.x - v->frame_.x, at.y - v->frame_.y};
        bool within = v->hitTest(local);
        if (!within && v->clips) return nullptr;
        if (within && v->interceptsAt(local)) return v;
        for (size_t i = v->children_.size(); i-- > 0;)
            if (View* found = self(self, v->children_[i].get(), local)) return found;
        return within ? v : nullptr;
    };
    return root ? find(find, root.get(), p) : nullptr;
}

// Calls fn for the view and its parents until one returns true.  Handlers may
// remove or destroy any view.
struct Bubble {
    bool handled = false;
    ViewRef view;
};
template <class F>
static Bubble bubble(View* start, F fn)
{
    Bubble result;
    ViewRef v(start);
    // A disabled view swallows nothing, but neither it nor anything in it reacts.
    for (View* p = start; p; p = p->parent())
        if (!p->enabled()) v = p->parent();
    while (v) {
        ViewRef next(v->parent());
        if (fn(v.get())) {
            result.handled = true;
            result.view = v;
            return result;
        }
        v = next;
    }
    return result;
}

void WindowPrivate::updateHover()
{
    std::vector<View*> path;
    if (pointerInside) {
        View* target = hit(pointer);
        if (capture && !inside(target, capture)) target = nullptr;
        for (View* v = target; v; v = v->parent_) path.insert(path.begin(), v);
    }
    size_t same = 0;
    while (same < path.size() && same < hoverPath.size() && path[same] == hoverPath[same]) same++;
    if (same == path.size() && same == hoverPath.size()) return;
    EventLoop::Scope scope;
    std::vector<ViewRef> leaving(hoverPath.begin() + static_cast<ptrdiff_t>(same), hoverPath.end());
    std::vector<ViewRef> entering(path.begin() + static_cast<ptrdiff_t>(same), path.end());
    hoverPath = std::move(path);
    for (ViewRef& v : leaving)
        if (v) v->hovered_ = false;
    for (ViewRef& v : entering)
        if (v) v->hovered_ = true;
    for (size_t i = leaving.size(); i-- > 0;)
        if (leaving[i]) leaving[i]->mouseLeave();
    for (ViewRef& v : entering)
        if (v && v->hovered_) v->mouseEnter();
    hoverChanged();
}

static MouseEvent mouseEvent(const View* v, Point windowPos, Mods mods, int button = 0,
                             int clicks = 1, uint32_t serial = 0)
{
    MouseEvent e;
    e.pos = v->fromWindow(windowPos);
    e.windowPos = windowPos;
    e.button = button;
    e.clicks = clicks;
    e.mods = mods;
    e.serial = serial;
    return e;
}

void WindowPrivate::pointerMove(Point p, Mods mods)
{
    EventLoop::Scope scope;
    pointer = p;
    pointerInside = true;
    pointerMods = mods;
    updateHover();
    if (capture) {
        capture->mouseDrag(mouseEvent(capture, p, mods, captureButton));
        return;
    }
    if (hoverPath.empty()) return;
    View* v = hoverPath.back();
    if (v->enabled()) v->mouseMove(mouseEvent(v, p, mods));
}

void WindowPrivate::pointerLeave()
{
    if (capture) return;                // the grab continues outside
    EventLoop::Scope scope;
    pointerInside = false;
    updateHover();
}

bool WindowPrivate::pointerDown(Point p, int button, int clicks, Mods mods, uint32_t serial)
{
    EventLoop::Scope scope;
    if (capture) return true;
    pointer = p;
    pointerInside = true;
    pressSerial = serial;
    if (keyboardUsed) {
        keyboardUsed = false;
        if (focus) focus->invalidate();
    }
    updateHover();
    View* target = hoverPath.empty() ? nullptr : hoverPath.back();
    if (button == 2 &&
        bubble(target, [&](View* v) { return v->contextMenuAt(v->fromWindow(p)); }).handled)
        return true;
    View* focusBefore = focus;
    Bubble b = bubble(target, [&](View* v) {
        return v->mouseDown(mouseEvent(v, p, mods, button, clicks, serial));
    });
    if (!b.handled) return false;
    if (b.view && inside(b.view.get(), root.get())) {
        View* v = b.view.get();
        capture = v;
        captureButton = button;
        if (v->focusable && v->clickFocus && focus == focusBefore) setFocus(v);
    }
    return true;
}

void WindowPrivate::pointerUp(Point p, int button, Mods mods)
{
    if (!capture || button != captureButton) return;
    EventLoop::Scope scope;
    pointer = p;
    View* v = capture;
    capture = nullptr;                  // before the call: mouseUp may open a menu
    v->mouseUp(mouseEvent(v, p, mods, button));
    updateHover();
}

// The server took the pointer (window move, drag and drop, popup).
void WindowPrivate::cancelCapture()
{
    if (!capture) return;
    EventLoop::Scope scope;
    View* v = capture;
    capture = nullptr;
    // Outside every view: a button that was pressed does not fire.
    v->mouseUp(mouseEvent(v, {-10000, -10000}, {}, captureButton));
    updateHover();
}

bool WindowPrivate::scroll(Point p, float dx, float dy, Mods mods)
{
    EventLoop::Scope scope;
    pointer = p;
    ScrollEvent e;
    e.dx = dx;
    e.dy = dy;
    e.mods = mods;
    if (mods.shift && dx == 0) std::swap(e.dx, e.dy);   // a wheel has only one axis
    bool handled = bubble(hit(p), [&](View* v) {
        e.pos = v->fromWindow(p);
        return v->scroll(e);
    }).handled;
    updateHover();
    return handled;
}

Cursor WindowPrivate::cursorHere() const
{
    for (size_t i = hoverPath.size(); i-- > 0;) {
        View* v = hoverPath[i];
        Cursor c = v->enabled() ? v->cursorAt(v->fromWindow(pointer)) : Cursor::Arrow;
        if (c != Cursor::Arrow) return c;
    }
    return Cursor::Arrow;
}

// --- Keys --------------------------------------------------------------------------------------
bool WindowPrivate::key(const KeyEvent& e)
{
    EventLoop::Scope scope;
    bool modifier = e.code == KEY_LEFTSHIFT || e.code == KEY_RIGHTSHIFT || e.code == KEY_LEFTCTRL ||
                    e.code == KEY_RIGHTCTRL || e.code == KEY_LEFTALT || e.code == KEY_RIGHTALT ||
                    e.code == KEY_LEFTMETA || e.code == KEY_RIGHTMETA;
    if (!modifier && !keyboardUsed) {
        keyboardUsed = true;
        if (focus) focus->invalidate();
    }
    return bubble(focus, [&](View* v) { return v->keyDown(e); }).handled;
}
void WindowPrivate::keyUp(const KeyEvent& e)
{
    EventLoop::Scope scope;
    if (focus) focus->keyUp(e);
}
bool WindowPrivate::contextMenuKey()
{
    EventLoop::Scope scope;
    View* target = focus ? focus : root.get();
    return bubble(target, [&](View* v) {
        return v->contextMenuAt({std::min(12.0f, v->bounds().w / 2), std::min(12.0f, v->bounds().h / 2)});
    }).handled;
}

// --- Drops ----------------------------------------------------------------------------------------
int WindowPrivate::dragOver(Point p, const DataBundle& data, int offered, Mods mods)
{
    EventLoop::Scope scope;
    int action = DropNone;
    Bubble b = bubble(hit(p), [&](View* v) {
        DragEvent e;
        e.pos = v->fromWindow(p);
        e.data = &data;
        e.offered = offered;
        e.mods = mods;
        action = v->dragOver(e);
        return action != DropNone;
    });
    View* target = b.view.get();
    if (dropView && dropView != target) {
        ViewRef old(dropView);
        dropView = nullptr;
        old->dragLeave();
    }
    dropView = target && inside(target, root.get()) ? target : nullptr;
    return dropView ? action : static_cast<int>(DropNone);
}
void WindowPrivate::dragLeave()
{
    EventLoop::Scope scope;
    View* v = dropView;
    dropView = nullptr;
    if (v) v->dragLeave();
}
int WindowPrivate::drop(Point p, const DataBundle& data, int offered, Mods mods)
{
    EventLoop::Scope scope;
    if (dragOver(p, data, offered, mods) == DropNone || !dropView) return DropNone;
    View* v = dropView;
    dropView = nullptr;
    DragEvent e;
    e.pos = v->fromWindow(p);
    e.data = &data;
    e.offered = offered;
    e.mods = mods;
    ViewRef alive(v);
    int action = v->dropped(e);
    if (alive) v->dragLeave();
    return action;
}

}  // namespace mk
