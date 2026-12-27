#include <minikit/minikit.h>

#include <cmath>
#include <cstring>

#include "../core/theme.h"
#include "frame.h"
#include "private.h"

namespace mk {

std::vector<Window*>& allWindows()
{
    static auto* list = new std::vector<Window*>;
    return *list;
}
Window::Private* findWindow(uint32_t id)
{
    for (Window* w : allWindows())
        if (w->d->id == id) return w->d;
    return nullptr;
}
WindowPrivate* hostOf(const Window* window) { return window ? window->d : nullptr; }

static int toPixels(float v) { return static_cast<int>(std::floor(v * layoutScale + 0.5f)); }
static uint32_t newId()
{
    static uint32_t headless = 1u << 30;
    Application::Private* a = appPrivate();
    return a ? a->nextId++ : headless++;
}

// --- Construction ----------------------------------------------------------------------
Window::Private::Private(Window* w, WindowOptions o) : WindowPrivate(w), options(std::move(o)), id(newId())
{
    bool standard = options.style != WindowStyle::Dialog && options.style != WindowStyle::Borderless;
    if (options.style == WindowStyle::Dialog) kind = LUMA_KIND_DIALOG;
    flags = LUMA_WF_CLOSABLE;
    if (standard) flags |= LUMA_WF_MINIMIZABLE;
    if (options.resizable && options.style != WindowStyle::Borderless) flags |= LUMA_WF_RESIZABLE;
    if (standard && options.resizable) flags |= LUMA_WF_ZOOMABLE;
    radius = theme().windowRadius;
}
Window::Private::~Private()
{
    hideTooltip();
    releaseBuffers();
}

Window::Window(WindowOptions options) : d(nullptr)
{
    d = new Private(this, std::move(options));
    allWindows().push_back(this);
    auto frame = std::make_unique<WindowFrame>(d);
    d->frame = frame.get();
    d->contentHost = frame->add<View>();
    d->contentHost->name = "content";
    d->titleBar = frame->add<TitleBar>(d);
    d->setRoot(std::move(frame));
}

Window::~Window()
{
    if (d->shown && !d->options.autosave.empty()) d->saveGeometry();
    menus::windowGone(d);
    auto& list = allWindows();
    for (size_t i = 0; i < list.size(); i++)
        if (list[i] == this) {
            list.erase(list.begin() + static_cast<ptrdiff_t>(i));
            break;
        }
    if (Application::Private* a = appPrivate()) {
        auto& h = a->focusHistory;
        for (size_t i = h.size(); i-- > 0;)
            if (h[i] == d) h.erase(h.begin() + static_cast<ptrdiff_t>(i));
    }
    d->setParent(nullptr);
    // Popups and dialogs do not outlive the window they belong to.
    while (!d->children.empty()) {
        Private* child = d->children.back();
        child->setParent(nullptr);
        // Their callbacks may refer to views of this window.
        child->dismissed = nullptr;
        child->window->onClosed = nullptr;
        child->window->destroy();
    }
    if (d->created && connection()) {
        luma_header gone = {LUMA_WINDOW_DESTROY, 0, d->id};
        connection()->send(&gone, sizeof(gone));
    }
    delete d;
    d = nullptr;
}

void Window::Private::setParent(Private* p)
{
    if (parent)
        for (size_t i = 0; i < parent->children.size(); i++)
            if (parent->children[i] == this) {
                parent->children.erase(parent->children.begin() + static_cast<ptrdiff_t>(i));
                break;
            }
    parent = p;
    if (p) p->children.push_back(this);
}

// --- Structure ------------------------------------------------------------------------------
float Window::Private::barHeight() const
{
    switch (options.style) {
    case WindowStyle::Borderless: return 0;
    case WindowStyle::Unified:
    case WindowStyle::FullContent: return theme().toolbarHeight;
    default: return state & LUMA_STATE_FULLSCREEN ? 0 : theme().titleBarHeight;
    }
}
bool Window::Private::translucentSidebar() const
{
    // Costs a blur of a large area for every change behind the window; an opaque
    // sidebar is the normal look of the design.
    return sidebarWidth > 0 && connected() && !theme().reduceTransparency && sidebarMaterial();
}
bool Window::Private::glassToolbar() const
{
    return connected() && drawsBackground && kind < LUMA_KIND_POPUP &&
           barHeight() > 0 && options.style != WindowStyle::FullContent &&
           !theme().reduceTransparency && !theme().highContrast;
}
bool Window::Private::opaque() const
{
    return !popup() && drawsBackground && !glassToolbar() && !translucentSidebar() && kind < LUMA_KIND_DESKTOP;
}

View* Window::content() const { return d->contentHost; }
void Window::setContentView(std::unique_ptr<View> view)
{
    d->contentHost->removeAll();
    if (view) d->contentHost->addView(std::move(view));
}
Stack* Window::toolbarLeft() { return d->titleBar->left; }
Stack* Window::toolbarCenter() { return d->titleBar->center; }
Stack* Window::toolbarRight() { return d->titleBar->right; }

void Window::setSidebarWidth(float width)
{
    if (width == d->sidebarWidth) return;
    d->sidebarWidth = std::max(0.0f, width);
    d->updateMaterials();
    d->damageAll();
}

void Window::Private::updateMaterials()
{
    if (!created || !connected()) return;
    std::vector<luma_material> items = customMaterials;
    int w = toPixels(size.w), h = toPixels(size.h);
    if (kind == LUMA_KIND_POPUP && !theme().reduceTransparency && items.empty())
        items.push_back({{0, 0, w, h}, toPixels(radius), LUMA_MATERIAL_MENU});
    if (glassToolbar())
        items.push_back({{0, 0, w, toPixels(barHeight())}, 0, LUMA_MATERIAL_TITLEBAR});
    if (translucentSidebar()) {
        int top = options.style == WindowStyle::FullContent ? 0 : toPixels(barHeight());
        items.push_back({{0, top, toPixels(sidebarWidth), h - top}, 0, LUMA_MATERIAL_SIDEBAR});
    }
    if (items.size() > LUMA_MAX_RECTS) items.resize(LUMA_MAX_RECTS);
    auto m = message<luma_window_materials>(LUMA_WINDOW_MATERIALS, id);
    m.count = static_cast<uint32_t>(items.size());
    connection()->send(&m, sizeof(m), items.data(), items.size() * sizeof(luma_material));
}

Size Window::Private::naturalSize()
{
    float top = options.style == WindowStyle::FullContent ? 0 : barHeight();
    float width = options.size.w > 0 ? options.size.w : 1e6f;
    Size n = contentHost->measured({width, 1e6f});
    Size s = options.size;
    if (s.w <= 0) s.w = std::max(n.w, options.style == WindowStyle::Borderless ? 1 : options.minSize.w);
    if (s.h <= 0) {
        n = contentHost->measured({s.w, 1e6f});
        s.h = n.h + top;
    }
    return {std::max(1.0f, ceilToPixel(s.w)), std::max(1.0f, ceilToPixel(s.h))};
}

// --- Properties --------------------------------------------------------------------------------
void Window::setTitle(std::string title)
{
    if (title == d->options.title) return;
    d->options.title = std::move(title);
    d->titleBar->invalidate();
    if (d->created && connection()) {
        auto m = message<luma_window_title>(LUMA_WINDOW_TITLE, d->id);
        copyText(m.title, d->options.title);
        connection()->send(&m, sizeof(m));
    }
    if (Application::Private* a = appPrivate()) a->menuDirty = true;
}
const std::string& Window::title() const { return d->options.title; }
void Window::setSubtitle(std::string subtitle)
{
    d->subtitle = std::move(subtitle);
    d->titleBar->invalidate();
}
void Window::setModified(bool modified)
{
    if (modified == d->modified) return;
    d->modified = modified;
    d->titleBar->invalidate();
}
Size Window::size() const { return d->size; }
float Window::scale() const { return layoutScale; }
bool Window::isActive() const { return d->active; }
bool Window::isFullscreen() const { return d->state & LUMA_STATE_FULLSCREEN; }
bool Window::isVisible() const
{
    return d->shown && !d->closing && !d->appHidden && !(d->state & LUMA_STATE_MINIMIZED);
}
View* Window::focusedView() const { return d->focus; }
void Window::setFocus(View* view) { d->setFocus(view); }
void Window::addShortcut(Shortcut s, std::function<void()> action)
{
    d->shortcuts.emplace_back(s, std::move(action));
}

// --- Showing -------------------------------------------------------------------------------------
bool Window::Private::connected() const { return connection() != nullptr; }

void Window::show()
{
    if (d->closing) return;
    if (!d->shown) {
        d->shown = true;
        if (!d->options.autosave.empty()) d->loadGeometry();
        d->setSize(d->naturalSize());
        if (!d->focus && !d->popup()) {
            // Dialogs start in their first field, documents without a focus.
            if (d->kind == LUMA_KIND_DIALOG) {
                d->layout();                // views without a size cannot have the focus
                std::vector<View*> order = d->focusOrder();
                if (!order.empty()) d->setFocus(order[0]);
            }
        }
        if (d->connected()) {
            d->create();
        } else {
            uint32_t state = LUMA_STATE_VISIBLE;
            if (d->kind != LUMA_KIND_TOOLTIP && !(d->flags & LUMA_WF_NO_FOCUS)) {
                for (Window* w : allWindows())
                    if (w != this && !d->popup()) w->d->applyState(w->d->state & ~static_cast<uint32_t>(LUMA_STATE_FOCUSED));
                state |= LUMA_STATE_FOCUSED;
            }
            d->configured = true;
            d->applyState(state);
        }
        if (Application::Private* a = appPrivate()) a->menuDirty = true;
        return;
    }
    d->appHidden = false;
    d->setState(LUMA_STATE_VISIBLE | LUMA_STATE_FOCUSED, LUMA_STATE_MINIMIZED);
}

void Window::Private::create()
{
    created = true;
    auto m = message<luma_window_create>(LUMA_WINDOW_CREATE, id);
    m.kind = static_cast<uint32_t>(kind);
    m.flags = flags;
    m.parent = parent ? parent->id : 0;
    m.rect = {wantedPosition.x, wantedPosition.y, toPixels(size.w), toPixels(size.h)};
    if (flags & LUMA_WF_RESIZABLE) {
        m.min_w = toPixels(options.minSize.w);
        m.min_h = toPixels(options.minSize.h);
    }
    m.radius = toPixels(radius);
    m.anchor = anchor;
    m.side = side;
    copyText(m.title, options.title);
    connection()->send(&m, sizeof(m));
    updateMaterials();
}

void Window::Private::sendLimits()
{
    if (!created || !connected()) return;
    auto m = message<luma_window_limits>(LUMA_WINDOW_LIMITS, id);
    if (flags & LUMA_WF_RESIZABLE) {
        m.min_w = toPixels(options.minSize.w);
        m.min_h = toPixels(options.minSize.h);
    }
    m.flags = flags;
    m.radius = toPixels(radius);
    connection()->send(&m, sizeof(m));
}

void Window::Private::setState(uint32_t set, uint32_t clear)
{
    if (created && connected()) {
        auto m = message<luma_window_state>(LUMA_WINDOW_STATE, id);
        m.set = set;
        m.clear = clear;
        connection()->send(&m, sizeof(m));
        return;
    }
    if (set & LUMA_STATE_FOCUSED)
        for (Window* w : allWindows())
            if (w->d != this) w->d->applyState(w->d->state & ~static_cast<uint32_t>(LUMA_STATE_FOCUSED));
    applyState((state | set) & ~clear);
}

void Window::Private::applyState(uint32_t now)
{
    uint32_t changed = now ^ state;
    if (!changed) return;
    EventLoop::Scope scope;
    state = now;
    if (changed & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED)) {
        frame->relayout();
        damageAll();
    }
    // A popup with the grab has the keyboard although its parent stays in front.
    bool on = (now & LUMA_STATE_FOCUSED) || (kind == LUMA_KIND_POPUP && (flags & LUMA_WF_GRAB));
    if (on != active) {
        setActive(on);
        damageAll();                    // the selection of lists changes as well
        if (!on) hideTooltip();
        Application::Private* a = appPrivate();
        if (on && a && !popup()) {
            auto& h = a->focusHistory;
            for (size_t i = h.size(); i-- > 0;)
                if (h[i] == this) h.erase(h.begin() + static_cast<ptrdiff_t>(i));
            h.push_back(this);
        }
        std::function<void()> f = on ? window->onActivate : window->onDeactivate;
        if (f) f();
    }
    wake();
}

void Window::Private::configure(const luma_configure& c)
{
    // Anything else would be a broken server; an empty window is allowed.
    const int limit = 16384;
    int w = std::clamp(c.rect.w, 0, limit), h = std::clamp(c.rect.h, 0, limit);
    configured = true;
    serial = c.serial;
    screenRect = {c.rect.x, c.rect.y, w, h};
    Size s = {static_cast<float>(w) / layoutScale, static_cast<float>(h) / layoutScale};
    bool resized = toPixels(size.w) != w || toPixels(size.h) != h;
    if (resized) {
        size = {-1, -1};
        setSize(s);
        updateMaterials();
    }
    applyState(c.state);
    wake();
    if (resized && window->onResize) {
        EventLoop::Scope scope;
        std::function<void()> f = window->onResize;
        f();
    }
}

void Window::resize(Size s)
{
    if (!d->shown) {
        d->options.size = s;
        return;
    }
    if (d->flags & LUMA_WF_RESIZABLE) s = {std::max(s.w, d->options.minSize.w), std::max(s.h, d->options.minSize.h)};
    if (d->created && d->connected()) {
        auto m = message<luma_window_geometry>(LUMA_WINDOW_GEOMETRY, d->id);
        m.rect = {LUMA_AUTO, LUMA_AUTO, std::max(1, toPixels(s.w)), std::max(1, toPixels(s.h))};
        connection()->send(&m, sizeof(m));
        return;
    }
    d->setSize({std::max(0.0f, s.w), std::max(0.0f, s.h)});
    if (onResize) onResize();
}
void Window::center()
{
    // New windows are centred by the server; a window that is open stays put.
    if (!d->shown) d->wantedPosition = {LUMA_AUTO, LUMA_AUTO, 0, 0};
}

void Window::minimize() { if (d->flags & LUMA_WF_MINIMIZABLE) d->setState(LUMA_STATE_MINIMIZED, 0); }
void Window::toggleZoom()
{
    if (!(d->flags & LUMA_WF_ZOOMABLE)) return;
    if (d->state & LUMA_STATE_ZOOMED) d->setState(0, LUMA_STATE_ZOOMED);
    else d->setState(LUMA_STATE_ZOOMED, 0);
}
void Window::toggleFullscreen()
{
    if (d->state & LUMA_STATE_FULLSCREEN) d->setState(0, LUMA_STATE_FULLSCREEN);
    else d->setState(LUMA_STATE_FULLSCREEN, 0);
}
void Window::activate()
{
    if (!d->shown) return show();
    d->appHidden = false;
    d->setState(LUMA_STATE_VISIBLE | LUMA_STATE_FOCUSED, LUMA_STATE_MINIMIZED);
}

void Window::presentSheet(Window* dialog)
{
    if (!dialog || dialog == this) return;
    dialog->d->kind = LUMA_KIND_DIALOG;
    dialog->d->flags |= LUMA_WF_MODAL;
    dialog->d->setParent(d);
    dialog->show();
}

// --- Closing ---------------------------------------------------------------------------------------
void Window::close()
{
    if (d->closing) return;
    EventLoop::Scope scope;
    if (onClose) {
        std::function<bool()> ask = onClose;        // may replace itself
        if (!ask()) return;
    }
    destroy();
}

void Window::destroy()
{
    if (d->closing) return;
    d->closing = true;
    if (d->capture) d->capture = nullptr;
    d->hideTooltip();
    if (d->shown && !d->options.autosave.empty()) d->saveGeometry();
    d->options.autosave.clear();
    // The object lives until the current event has been delivered.
    EventLoop::get().later([w = this, id = d->id] {
        if (Private* p = findWindow(id); p && p->window == w) p->finishClose();
    });
    EventLoop::get().post([] {});                   // in case no event is running
}
void Window::Private::finishClose()
{
    std::function<void()> closed = window->onClosed, gone = std::move(dismissed);
    dismissed = nullptr;
    bool wasActive = active, wasPopup = popup();
    if (closed) closed();
    delete window;                                  // `this` is gone from here on
    if (gone) gone();
    if (Application::Private* a = appPrivate()) {
        a->menuDirty = true;
        if (!wasPopup) a->windowClosed();
    } else if (wasActive && !wasPopup) {
        // Without a server the next window in front gets the keyboard.
        for (size_t i = allWindows().size(); i-- > 0;) {
            Private* p = allWindows()[i]->d;
            if (p->popup() || !p->shown || p->closing) continue;
            p->setState(LUMA_STATE_FOCUSED, 0);
            break;
        }
    }
}

// --- Drawing -----------------------------------------------------------------------------------------
Buffer* Window::Private::freeBuffer()
{
    gfx_rect all = pixels();
    // Buffers of an old size go as soon as the server has released them.
    for (size_t i = buffers.size(); i-- > 0;) {
        Buffer* b = buffers[i].get();
        bool fits = b->surface.width == all.w && b->surface.height == all.h && b->surface.opaque == opaque();
        if (fits || b->busy) continue;
        luma_buffer m = message<luma_buffer>(LUMA_BUFFER_DESTROY, id);
        m.buffer = b->id;
        connection()->send(&m, sizeof(m));
        if (front == b) front = nullptr;
        b->memory.release();
        buffers.erase(buffers.begin() + static_cast<ptrdiff_t>(i));
    }
    int fitting = 0;
    for (auto& b : buffers) {
        if (b->surface.width != all.w || b->surface.height != all.h || b->surface.opaque != opaque()) continue;
        if (!b->busy) return b.get();
        fitting++;
    }
    if (fitting >= 3) return nullptr;               // wait for LUMA_BUFFER_RELEASE
    auto b = std::make_unique<Buffer>();
    size_t stride = (static_cast<size_t>(all.w) + 15) / 16 * 16;
    if (!b->memory.create("window", stride * static_cast<size_t>(all.h) * 4)) {
        base::logError("no memory for a window of %d x %d pixels", all.w, all.h);
        return nullptr;
    }
    b->id = newId();
    b->surface = gfx_surface_wrap(static_cast<uint32_t*>(b->memory.data), all.w, all.h, static_cast<int>(stride), opaque());
    gfx_region_add(&b->stale, all);
    auto m = message<luma_buffer_create>(LUMA_BUFFER_CREATE, id);
    m.buffer = b->id;
    m.width = all.w;
    m.height = all.h;
    m.stride = static_cast<int32_t>(stride * 4);
    m.opaque = opaque();
    connection()->send(&m, sizeof(m), b->memory.fd);
    b->memory.closeFd();                            // the mapping is enough for us
    buffers.push_back(std::move(b));
    return buffers.back().get();
}
void Window::Private::releaseBuffers()
{
    for (auto& b : buffers) b->memory.release();
    buffers.clear();
    front = nullptr;
}
void Window::Private::bufferReleased(uint32_t buffer)
{
    for (auto& b : buffers)
        if (b->id == buffer) b->busy = false;
}

static long areaOf(const gfx_region& r)
{
    long sum = 0;
    for (int i = 0; i < r.count; i++) sum += static_cast<long>(r.rects[i].w) * r.rects[i].h;
    return sum;
}

void Window::Private::renderInto(gfx_surface* target, const gfx_region& region)
{
    // One pass over the tree per rectangle, or one for all when they nearly
    // fill their bounding box.
    gfx_rect box = gfx_region_bounds(&region);
    gfx_region parts = region;
    if (region.count > 6 || areaOf(region) * 4 > static_cast<long>(box.w) * box.h * 3) {
        gfx_region_clear(&parts);
        gfx_region_add(&parts, box);
    }
    paintedPixels = static_cast<int>(areaOf(parts));
    for (int i = 0; i < parts.count; i++) {
        if (!target->opaque) gfx_clear(target, parts.rects[i], 0);
        paint(target, parts.rects[i]);
    }
}

int Window::Private::drawFrame()
{
    if (!created || !configured || closing || !connected()) return -1;
    bool answer = serial != committedSerial || !front;      // the server waits for us
    if (!answer && (!(state & LUMA_STATE_VISIBLE) || framePending)) return -1;
    if (!framePending) tickAnimations(window);
    if (closing) return -1;
    layout();
    gfx_rect all = pixels();
    if (gfx_rect_empty(all)) {
        committedSerial = serial;                           // nothing to show at all
        return -1;
    }
    if (gfx_region_empty(&damage) && !answer) return hasAnimations(window) ? 16 : -1;
    Buffer* b = freeBuffer();
    if (!b) return buffers.empty() ? 250 : -1;              // out of memory: try again later

    gfx_region now = damage;
    gfx_region_clear(&damage);                              // paint() may invalidate again
    for (auto& other : buffers)
        for (int i = 0; i < now.count; i++)
            gfx_region_add(&other->stale,
                           gfx_rect_intersect(now.rects[i], {0, 0, other->surface.width, other->surface.height}));
    // Pixels that only this buffer missed are copied from the one on screen.
    bool copyable = front && front != b && front->surface.width == all.w && front->surface.height == all.h &&
                    front->surface.opaque == b->surface.opaque;
    if (copyable) {
        gfx_region missed = b->stale;
        for (int i = 0; i < now.count; i++) gfx_region_subtract(&missed, now.rects[i]);
        for (int i = 0; i < missed.count; i++)
            gfx_copy(&b->surface, missed.rects[i].x, missed.rects[i].y, &front->surface, missed.rects[i]);
        renderInto(&b->surface, now);
    } else {
        renderInto(&b->surface, b->stale);
    }
    gfx_region_clear(&b->stale);

    auto m = message<luma_commit>(LUMA_COMMIT, id);
    m.buffer = b->id;
    m.serial = serial;
    m.flags = LUMA_COMMIT_FRAME;
    luma_rect rects[LUMA_MAX_RECTS];
    bool whole = !front || front->surface.width != all.w || front->surface.height != all.h;
    if (!whole)
        for (int i = 0; i < now.count && i < LUMA_MAX_RECTS; i++)
            rects[m.count++] = {now.rects[i].x, now.rects[i].y, now.rects[i].w, now.rects[i].h};
    if (!whole && m.count == 0) rects[m.count++] = {0, 0, 1, 1};    // 0 would mean everything
    connection()->send(&m, sizeof(m), rects, m.count * sizeof(luma_rect));
    b->busy = true;
    front = b;
    committedSerial = serial;
    framePending = true;
    return -1;
}

Image Window::snapshot()
{
    if (!d->shown) d->setSize(d->naturalSize());
    d->layout();
    gfx_rect all = d->pixels();
    Image image(gfx_surface_create(all.w, all.h));
    if (!image) return image;
    gfx_region pending = d->damage;
    gfx_region everything = {};
    gfx_region_add(&everything, all);
    d->solid = true;
    d->renderInto(const_cast<gfx_surface*>(image.surface()), everything);
    d->solid = false;
    d->damage = pending;
    return image;
}

void Window::Private::scaleChanged(float before)
{
    Size s = size;
    if (configured && connected()) s = {static_cast<float>(screenRect.w) / before, static_cast<float>(screenRect.h) / before};
    root->themeChanged();
    if (created && connected() && !popup()) {
        sendLimits();
        auto m = message<luma_window_geometry>(LUMA_WINDOW_GEOMETRY, id);
        m.rect = {LUMA_AUTO, LUMA_AUTO, std::max(1, toPixels(s.w)), std::max(1, toPixels(s.h))};
        connection()->send(&m, sizeof(m));
    }
    size = {-1, -1};
    setSize(s);
}

// --- Geometry that survives the program ------------------------------------------------------------------
static std::string geometryDomain()
{
    Application::Private* a = appPrivate();
    return (a ? a->id : std::string("minikit")) + ".windows";
}
void Window::Private::saveGeometry()
{
    if (state & (LUMA_STATE_FULLSCREEN | LUMA_STATE_MINIMIZED | LUMA_STATE_ZOOMED | LUMA_STATE_SNAPPED)) return;
    base::Prefs prefs(geometryDomain());
    Point at = {static_cast<float>(screenRect.x) / layoutScale, static_cast<float>(screenRect.y) / layoutScale};
    prefs.set(options.autosave.c_str(), base::format("%.0f,%.0f,%.0f,%.0f", static_cast<double>(at.x), static_cast<double>(at.y),
                                                     static_cast<double>(size.w), static_cast<double>(size.h)));
}
void Window::Private::loadGeometry()
{
    base::Prefs prefs(geometryDomain());
    std::vector<std::string> parts = base::split(prefs.get(options.autosave.c_str()), ',');
    if (parts.size() != 4) return;
    int64_t v[4];
    for (int i = 0; i < 4; i++)
        if (!base::parseInt(parts[static_cast<size_t>(i)], &v[i]) || v[i] < -20000 || v[i] > 20000) return;
    Size screen = screenSizeLogical();
    if (v[2] < 1 || v[3] < 1) return;
    if (flags & LUMA_WF_RESIZABLE)
        options.size = {std::clamp(static_cast<float>(v[2]), options.minSize.w, std::max(options.minSize.w, screen.w)),
                        std::clamp(static_cast<float>(v[3]), options.minSize.h, std::max(options.minSize.h, screen.h))};
    // Only positions that are still on the screen, and not those of a sibling.
    float x = static_cast<float>(v[0]), y = static_cast<float>(v[1]);
    if (x + 80 > screen.w || y + 40 > screen.h || x + options.size.w < 80 || y < 0) return;
    for (Window* other : allWindows())
        if (other->d != this && other->d->shown && other->d->options.autosave == options.autosave) return;
    wantedPosition = {toPixels(x), toPixels(y), 0, 0};
}

}  // namespace mk
