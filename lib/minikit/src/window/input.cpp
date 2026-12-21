// Input from the server, keyboard conventions, tool tips, popups.
#include <minikit/minikit.h>

#include <cmath>
#include <cstring>

#include "../core/theme.h"
#include "frame.h"
#include "private.h"

namespace mk {

static Mods modsOf(uint32_t m)
{
    Mods mods;
    mods.shift = m & LUMA_MOD_SHIFT;
    mods.ctrl = m & LUMA_MOD_CTRL;
    mods.alt = m & LUMA_MOD_ALT;
    mods.super = m & LUMA_MOD_SUPER;
    return mods;
}
static Point logical(int32_t x, int32_t y)
{
    return {static_cast<float>(x) / layoutScale, static_cast<float>(y) / layoutScale};
}

// --- Pointer ---------------------------------------------------------------------------
void Window::Private::pointerEvent(const luma_pointer& e)
{
    if (closing) return;
    if (Application::Private* a = appPrivate())
        if (e.kind == LUMA_POINTER_DOWN) a->lastPointerSerial = e.serial;
    if (menus::active() && menus::pointer(this, e)) return;
    Point p = logical(e.x, e.y);
    Mods mods = modsOf(e.mods);
    switch (e.kind) {
    case LUMA_POINTER_ENTER:
    case LUMA_POINTER_MOVE:
        pointerMove(p, mods);
        break;
    case LUMA_POINTER_LEAVE:
        pointerLeave();
        shownCursor = Cursor::Arrow;            // the next window sets its own
        hideTooltip();
        return;
    case LUMA_POINTER_DOWN:
        hideTooltip();
        pointerDown(p, static_cast<int>(e.button), std::clamp(static_cast<int>(e.clicks), 1, 3), mods, e.serial);
        break;
    case LUMA_POINTER_UP:
        pointerUp(p, static_cast<int>(e.button), mods);
        break;
    default:
        return;
    }
    updateCursor();
}

void Window::Private::scrollEvent(const luma_scroll& e)
{
    if (closing) return;
    if (menus::active() && menus::scroll(this, e)) return;
    if (!std::isfinite(e.dx) || !std::isfinite(e.dy)) return;
    hideTooltip();
    WindowPrivate::scroll(logical(e.x, e.y), std::clamp(e.dx, -1000.0f, 1000.0f), std::clamp(e.dy, -1000.0f, 1000.0f),
                          modsOf(e.mods));
}

void Window::Private::startMove(uint32_t edges)
{
    if (!created || !connected()) return;
    auto m = message<luma_window_drag>(LUMA_WINDOW_DRAG, id);
    m.serial = pressSerial;
    m.edges = edges;
    connection()->send(&m, sizeof(m));
}

void Window::setCursor(Cursor c)
{
    d->override = c;
    d->hasOverride = c != Cursor::Arrow;
    d->updateCursor();
}
void Window::Private::updateCursor()
{
    if (closing || !pointerInside) return;
    Cursor c = hasOverride ? override : capture ? shownCursor : cursorHere();
    if (c == shownCursor) return;
    shownCursor = c;
    if (!created || !connected()) return;
    static constexpr luma_cursor map[] = {
        LUMA_CURSOR_ARROW, LUMA_CURSOR_TEXT, LUMA_CURSOR_HAND, LUMA_CURSOR_MOVE, LUMA_CURSOR_RESIZE_NS,
        LUMA_CURSOR_RESIZE_EW, LUMA_CURSOR_RESIZE_NESW, LUMA_CURSOR_RESIZE_NWSE, LUMA_CURSOR_CROSSHAIR,
        LUMA_CURSOR_NOT_ALLOWED, LUMA_CURSOR_WAIT, LUMA_CURSOR_GRAB, LUMA_CURSOR_GRABBING, LUMA_CURSOR_HIDDEN};
    auto m = message<luma_value>(LUMA_SET_CURSOR, id);
    m.value = map[static_cast<int>(c)];
    connection()->send(&m, sizeof(m));
}

// --- Tool tips -----------------------------------------------------------------------------
namespace {

constexpr int tooltipDelay = 600;

class TooltipView : public View {
public:
    explicit TooltipView(std::string text) : text_(std::move(text)) {}
    static Font font() { return theme().caption.sized(12 * theme().textScale); }
    Size measure(Size) override
    {
        Size n = textSize(text_, font(), 320);
        return {n.w + 18, n.h + 8};
    }
    void paint(Painter& p) override
    {
        const Theme& t = theme();
        p.fill(bounds(), 6, t.tooltip);
        if (t.highContrast) p.stroke(bounds(), 6, 1, 0xffffffff);
        p.textBox(text_, {9, 4, bounds().w - 18, bounds().h - 8}, font(), t.onTooltip);
    }
private:
    std::string text_;
};

}  // namespace

void Window::Private::hoverChanged()
{
    View* target = nullptr;
    for (size_t i = hoverPath.size(); i-- > 0 && !target;)
        if (!hoverPath[i]->tooltip.empty()) target = hoverPath[i];
    if (target == tooltipFor.get() && target) return;
    hideTooltip();
    tooltipFor = target;
    if (target && !capture)
        tooltipTimer = EventLoop::get().startTimer(tooltipDelay, false, [this] {
            tooltipTimer = 0;
            showTooltip();
        });
}

void Window::Private::showTooltip()
{
    View* v = tooltipFor.get();
    if (!v || v->tooltip.empty() || closing || capture || menus::active() || !shown) return;
    auto view = std::make_unique<TooltipView>(v->tooltip);
    // Below the control, not below a pointer that may be anywhere in a large view.
    Rect r = v->frameInWindow();
    if (r.w > 200 || r.h > 60) r = {pointer.x - 6, pointer.y, 12, 16};
    r = {r.x, r.y - 6, r.w, r.h + 12};
    Window* w = openPopup(window, r, LUMA_BELOW, {}, LUMA_KIND_TOOLTIP, LUMA_WF_NO_FOCUS, 6, std::move(view), {});
    tooltipWindow = w->d;
}

void Window::Private::hideTooltip()
{
    if (tooltipTimer) EventLoop::get().stopTimer(tooltipTimer);
    tooltipTimer = 0;
    tooltipFor = nullptr;
    Private* open = tooltipWindow;
    tooltipWindow = nullptr;
    if (!open) return;
    // The server may already have closed it.
    for (Private* c : children)
        if (c == open) {
            open->window->destroy();
            return;
        }
}

void Window::Private::forget(View* subtree)
{
    if (inside(tooltipFor.get(), subtree)) hideTooltip();
    WindowPrivate::forget(subtree);
}

// --- Keyboard --------------------------------------------------------------------------------
void Window::Private::keyEvent(const luma_key& k)
{
    if (closing) return;
    KeyEvent e;
    e.code = static_cast<int>(k.code <= KEY_CODE_MAX ? k.code : 0);
    e.base = k.base;
    e.repeat = k.down == 2;
    e.mods = modsOf(k.mods);
    e.text = readText(k.text);
    if (!base::utf8Valid(e.text) || (!e.text.empty() && static_cast<unsigned char>(e.text[0]) < 32)) e.text.clear();
    if (k.down == 0) {
        keyUp(e);
        return;
    }
    hideTooltip();
    if (menus::active() && menus::key(e)) return;
    handleKey(e);
    updateCursor();
}

bool Window::Private::handleKey(const KeyEvent& e)
{
    EventLoop::Scope scope;
    if (key(e)) return true;
    if (closing) return true;
    for (size_t i = 0; i < shortcuts.size(); i++)
        if (shortcuts[i].first.matches(e)) {
            std::function<void()> action = shortcuts[i].second;
            if (action) action();
            return true;
        }
    // A dialog blocks the commands of the application except those for text.
    Application::Private* a = appPrivate();
    if (a && !e.mods.none()) {
        bool modal = popup() || (flags & LUMA_WF_MODAL);
        std::vector<MenuItem> edit;
        if (modal) edit = standardEditItems();
        else if (a->menuDirty) a->buildMenuBar();
        if (MenuItem* item = menus::findShortcut(modal ? edit : a->menuBar, e)) {
            std::function<void()> action = item->action;
            if (action) action();
            return true;
        }
    } else if (a && ((e.code >= KEY_F1 && e.code <= KEY_F10) || e.code == KEY_F11 || e.code == KEY_F12 ||
                     e.code == KEY_DELETE || e.code == KEY_ENTER || e.code == KEY_BACKSPACE)) {
        if (a->menuDirty) a->buildMenuBar();
        if (!popup() && !(flags & LUMA_WF_MODAL))
            if (MenuItem* item = menus::findShortcut(a->menuBar, e)) {
                std::function<void()> action = item->action;
                if (action) action();
                return true;
            }
    }
    if (window->onKey) {
        std::function<bool(const KeyEvent&)> f = window->onKey;
        if (f(e)) return true;
    }
    if (closing) return true;

    // The conventions every window follows.
    Mods shift;
    shift.shift = true;
    if (e.is(KEY_TAB) || e.is(KEY_TAB, shift)) {
        moveFocus(!e.mods.shift);
        return true;
    }
    if (!e.mods.none()) {
        if (e.is(KEY_F10, shift)) return contextMenuKey();
        return false;
    }
    switch (e.code) {
    case KEY_MENU: return contextMenuKey();
    case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN:
        return focus && moveFocus(e.code);
    case KEY_ENTER: case KEY_KPENTER:
        if (defaultButton && defaultButton->enabled()) {
            static_cast<Button*>(defaultButton.get())->click();
            return true;
        }
        return false;
    case KEY_ESC:
        if (cancelButton && cancelButton->enabled()) {
            static_cast<Button*>(cancelButton.get())->click();
            return true;
        }
        if (escapeCloses || (kind == LUMA_KIND_DIALOG && options.style == WindowStyle::Dialog)) {
            window->close();
            return true;
        }
        if (kind == LUMA_KIND_POPUP) {
            window->destroy();
            return true;
        }
        if (state & LUMA_STATE_FULLSCREEN && options.style != WindowStyle::Borderless) {
            window->toggleFullscreen();
            return true;
        }
        return false;
    }
    return false;
}

void Window::setDefaultButton(Button* button) { d->defaultButton = button; }
void Window::setCancelButton(Button* button) { d->cancelButton = button; }

// --- Popups --------------------------------------------------------------------------------------
Rect headlessPlacement(Rect a, Size s, luma_side side, Size screen)
{
    auto flip = [](float start, float end, float size, float limit, bool before) {
        float after = end, ahead = start - size;
        if (before) return ahead >= 0 || after + size > limit ? ahead : after;
        return after + size <= limit || ahead < 0 ? after : ahead;
    };
    Point p = {a.x, a.y};
    if (side == LUMA_BELOW || side == LUMA_ABOVE) p.y = flip(a.y, a.bottom(), s.h, screen.h, side == LUMA_ABOVE);
    else p.x = flip(a.x, a.right(), s.w, screen.w, side == LUMA_LEFT);
    p.x = std::max(0.0f, std::min(p.x, screen.w - s.w));
    p.y = std::max(0.0f, std::min(p.y, screen.h - s.h));
    return {p.x, p.y, s.w, s.h};
}

Window* openPopup(Window* parent, Rect anchor, luma_side side, Size size, luma_kind kind, uint32_t flags,
                  float radius, std::unique_ptr<View> content, std::function<void()> dismissed)
{
    WindowOptions o;
    o.size = size;
    o.minSize = {1, 1};
    o.style = WindowStyle::Borderless;
    o.resizable = false;
    Window* w = new Window(std::move(o));
    Window::Private* d = w->d;
    d->kind = kind;
    d->flags = flags;
    d->radius = radius;
    d->drawsBackground = false;
    d->side = side;
    d->dismissed = std::move(dismissed);
    d->setParent(privateOf(parent));
    auto px = [](float v) { return static_cast<int32_t>(std::floor(v * layoutScale + 0.5f)); };
    d->anchor = {px(anchor.x), px(anchor.y), std::max(1, px(anchor.w)), std::max(1, px(anchor.h))};
    w->setContentView(std::move(content));
    if (!d->connected()) {
        Size n = d->naturalSize();
        gfx_rect at = d->parent ? d->parent->screenRect : gfx_rect{0, 0, 0, 0};
        Rect r = headlessPlacement(anchor.offset(static_cast<float>(at.x) / layoutScale, static_cast<float>(at.y) / layoutScale),
                                   n, side, screenSizeLogical());
        d->screenRect = {px(r.x), px(r.y), px(r.w), px(r.h)};
    }
    w->show();
    return w;
}

Window* Popover::show(View* anchor, std::unique_ptr<View> content, Size size, std::function<void()> closed)
{
    Window* parent = anchor ? anchor->window() : nullptr;
    if (!parent || !content) return nullptr;
    Rect r = anchor->frameInWindow();
    r = {r.x, r.y - 4, r.w, r.h + 8};
    auto padded = std::make_unique<VStack>(0.0f, Insets(12));
    content->layout.grow = 1;
    padded->addView(std::move(content));
    return openPopup(parent, r, LUMA_BELOW, size, LUMA_KIND_POPUP, LUMA_WF_GRAB, theme().menuRadius,
                     std::move(padded), std::move(closed));
}

}  // namespace mk
