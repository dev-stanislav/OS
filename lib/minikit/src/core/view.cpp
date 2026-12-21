#include <minikit/view.h>

#include <minikit/window.h>

#include <cmath>

#include "host.h"
#include "theme.h"

namespace mk {

static WindowPrivate* hostOf(const View* v)
{
    Window* w = v->window();
    return w ? hostOf(w) : nullptr;
}

View::~View()
{
    ViewRef::viewDestroyed(this);
    // Children go first and still see a valid parent chain of plain views.
    children_.clear();
}

// --- Tree -------------------------------------------------------------------------
Window* View::window() const
{
    if (!attached_) return nullptr;
    const View* v = this;
    while (v->parent_) v = v->parent_;
    return v->window_;
}

void View::attachTree()
{
    if (attached_) return;
    attached_ = true;
    attached();
    // attached() may add or remove children.
    for (size_t i = 0; i < children_.size(); i++) children_[i]->attachTree();
}
void View::detachTree()
{
    if (!attached_) return;
    for (size_t i = 0; i < children_.size(); i++) children_[i]->detachTree();
    detached();
    attached_ = hovered_ = false;
}

View* View::addView(std::unique_ptr<View> child, int index)
{
    if (!child) return nullptr;
    View* raw = child.get();
    raw->parent_ = this;
    if (index < 0 || index > static_cast<int>(children_.size())) children_.push_back(std::move(child));
    else children_.insert(children_.begin() + index, std::move(child));
    if (attached_) raw->attachTree();
    relayout();
    if (raw->parent_) raw->invalidate();
    return raw;
}

std::unique_ptr<View> View::remove(View* child)
{
    for (size_t i = 0; i < children_.size(); i++) {
        if (children_[i].get() != child) continue;
        if (attached_) {
            child->invalidate();
            if (WindowPrivate* host = hostOf(this)) host->forget(child);
            child->detachTree();
        }
        // detached() may have changed the list.
        for (size_t k = 0; k < children_.size(); k++) {
            if (children_[k].get() != child) continue;
            std::unique_ptr<View> result = std::move(children_[k]);
            children_.erase(children_.begin() + static_cast<ptrdiff_t>(k));
            child->parent_ = nullptr;
            relayout();
            return result;
        }
        return nullptr;
    }
    return nullptr;
}

void View::removeFromParent()
{
    if (parent_) EventLoop::get().dispose(parent_->remove(this));
}
void View::removeAll()
{
    while (!children_.empty()) EventLoop::get().dispose(View::remove(children_.back().get()));
}

// --- Geometry ------------------------------------------------------------------------
Point View::toWindow(Point p) const
{
    for (const View* v = this; v; v = v->parent_) p.x += v->frame_.x, p.y += v->frame_.y;
    return p;
}
Point View::fromWindow(Point p) const
{
    Point origin = toWindow({0, 0});
    return {p.x - origin.x, p.y - origin.y};
}
Rect View::frameInWindow() const
{
    Point p = toWindow({0, 0});
    return {p.x, p.y, frame_.w, frame_.h};
}

Size View::measure(Size available)
{
    Size s;
    for (const auto& c : children_) {
        if (!c->visible_) continue;
        const Insets& m = c->layout.margin;
        Size n = c->measured({available.w - m.width(), available.h - m.height()});
        s.w = std::max(s.w, n.w + m.width());
        s.h = std::max(s.h, n.h + m.height());
    }
    return s;
}

void View::arrange()
{
    for (const auto& c : children_)
        if (c->visible_) c->setFrame(bounds().inset(c->layout.margin));
}

Size View::measured(Size available)
{
    const Layout& l = layout;
    Size a = {l.width >= 0 ? l.width : std::min(std::max(available.w, 0.0f), l.maxWidth),
              l.height >= 0 ? l.height : std::min(std::max(available.h, 0.0f), l.maxHeight)};
    for (int i = 0; i < cached_; i++)
        if (cache_[i].available.w == a.w && cache_[i].available.h == a.h) return cache_[i].size;
    Size s = l.width >= 0 && l.height >= 0 ? a : measure(a);
    s.w = l.width >= 0 ? l.width : std::max(l.minWidth, std::min(s.w, l.maxWidth));
    s.h = l.height >= 0 ? l.height : std::max(l.minHeight, std::min(s.h, l.maxHeight));
    s = {ceilToPixel(s.w), ceilToPixel(s.h)};
    cache_[cacheNext_] = {a, s};
    cacheNext_ = static_cast<uint8_t>((cacheNext_ + 1) % 3);
    cached_ = static_cast<uint8_t>(std::min(cached_ + 1, 3));
    return s;
}

void View::setFrame(Rect f)
{
    // Rounding the edges, not the size, keeps neighbours adjacent.
    float x = snapToPixel(f.x), y = snapToPixel(f.y);
    Rect r = {x, y, std::max(0.0f, snapToPixel(f.right()) - x), std::max(0.0f, snapToPixel(f.bottom()) - y)};
    const float tiny = 0.01f;
    bool moved = std::fabs(r.x - frame_.x) > tiny || std::fabs(r.y - frame_.y) > tiny;
    bool resized = std::fabs(r.w - frame_.w) > tiny || std::fabs(r.h - frame_.h) > tiny;
    if (moved || resized) {
        invalidate();
        frame_ = r;
        invalidate();
    }
    if (resized || needsLayout_) {
        needsLayout_ = false;
        arrange();
    }
}

void View::relayout()
{
    View* top = this;
    for (View* v = this; v; v = v->parent_) {
        v->needsLayout_ = true;
        v->cached_ = v->cacheNext_ = 0;
        top = v;
    }
    if (attached_ && top->window_)
        if (WindowPrivate* host = hostOf(top->window_)) {
            host->layoutNeeded = true;
            host->wake();
        }
}

void View::reveal(Rect r)
{
    if (parent_) parent_->reveal(r.offset(frame_.x, frame_.y));
}

// --- Painting ----------------------------------------------------------------------------
void View::invalidate()
{
    // Focus rings and small shadows are drawn around the view.
    const float around = clips ? 0 : 6;
    invalidate({-around, -around, frame_.w + 2 * around, frame_.h + 2 * around});
}
void View::invalidate(Rect r)
{
    if (!attached_) return;
    const View* v = this;
    for (;; v = v->parent_) {
        if (!v->visible_) return;
        if (v->clips) {
            float x = std::max(r.x, 0.0f), y = std::max(r.y, 0.0f);
            r = {x, y, std::min(r.right(), v->frame_.w) - x, std::min(r.bottom(), v->frame_.h) - y};
        }
        if (r.empty()) return;
        r = r.offset(v->frame_.x, v->frame_.y);
        if (!v->parent_) break;
    }
    if (v->window_)
        if (WindowPrivate* host = hostOf(v->window_)) host->addDamage(r);
}

void View::setVisible(bool v)
{
    if (v == visible_) return;
    invalidate();
    if (!v)
        if (WindowPrivate* host = hostOf(this)) host->forget(this);
    visible_ = v;
    relayout();
    invalidate();
}
void View::setOpacity(float v)
{
    v = std::clamp(v, 0.0f, 1.0f);
    if (v == opacity_) return;
    opacity_ = v;
    invalidate();
}

// --- Input -----------------------------------------------------------------------------------
bool View::enabled() const
{
    for (const View* v = this; v; v = v->parent_)
        if (!v->enabled_) return false;
    return true;
}
void View::setEnabled(bool v)
{
    if (v == enabled_) return;
    enabled_ = v;
    if (!v)
        if (WindowPrivate* host = hostOf(this))
            if (WindowPrivate::inside(host->focus, this)) host->setFocus(nullptr);
    invalidate();
}
bool View::contextMenuAt(Point p)
{
    if (!contextMenu) return false;
    Menu menu = contextMenu();
    if (menu.empty()) return false;
    menu.popup(this, p);
    return true;
}

void View::focus()
{
    if (WindowPrivate* host = hostOf(this)) host->setFocus(this);
}
bool View::focused() const
{
    WindowPrivate* host = hostOf(this);
    return host && host->active && host->focus == this;
}
bool View::focusRingVisible() const
{
    WindowPrivate* host = hostOf(this);
    return host && host->active && host->focus == this && host->keyboardUsed;
}

View* View::find(const std::string& wanted)
{
    if (name == wanted) return this;
    for (const auto& c : children_)
        if (View* v = c->find(wanted)) return v;
    return nullptr;
}

void View::themeChanged()
{
    cached_ = cacheNext_ = 0;
    needsLayout_ = true;
    for (size_t i = 0; i < children_.size(); i++) children_[i]->themeChanged();
    relayout();
    invalidate();
}

// --- Canvas ------------------------------------------------------------------------------------
void Canvas::paint(Painter& p)
{
    if (onPaint) onPaint(p, bounds());
}
bool Canvas::mouseDown(const MouseEvent& e) { return onMouseDown ? onMouseDown(e) : false; }
void Canvas::mouseDrag(const MouseEvent& e) { if (onMouseDrag) onMouseDrag(e); }
void Canvas::mouseUp(const MouseEvent& e) { if (onMouseUp) onMouseUp(e); }
void Canvas::mouseMove(const MouseEvent& e) { if (onMouseMove) onMouseMove(e); }
bool Canvas::keyDown(const KeyEvent& e) { return onKey ? onKey(e) : false; }
bool Canvas::scroll(const ScrollEvent& e) { return onScroll ? onScroll(e) : false; }

// --- Offscreen --------------------------------------------------------------------------------------
Image renderView(View& root, Size size, float scale, Color background)
{
    float saved = layoutScale;
    layoutScale = scale > 0 ? scale : 1;
    root.themeChanged();                            // sizes depend on the scale
    Size natural = root.measured({size.w > 0 ? size.w : 1e6f, size.h > 0 ? size.h : 1e6f});
    if (size.w <= 0) size.w = natural.w;
    if (size.h <= 0) size.h = natural.h;
    root.setFrame({0, 0, size.w, size.h});
    Image image(gfx_surface_create(static_cast<int>(size.w * layoutScale + 0.5f),
                                   static_cast<int>(size.h * layoutScale + 0.5f)));
    if (image) {
        gfx_surface* s = const_cast<gfx_surface*>(image.surface());
        gfx_clear(s, {0, 0, s->width, s->height}, gfx_premultiply(background));
        gfx_canvas canvas;
        gfx_canvas_init(&canvas, s);
        gfx_scale_by(&canvas, layoutScale, layoutScale);
        Painter painter(&canvas);
        WindowPrivate::paintTree(&root, painter);
        gfx_canvas_finish(&canvas);
    }
    layoutScale = saved;
    return image;
}

}  // namespace mk
