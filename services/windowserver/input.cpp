// Pointer and keyboard: routing, grabs, moving and resizing, shortcuts.
#include <algorithm>

#include <minios/input.h>

#include <base/system.h>

#include "compositor.h"
#include "server.h"

namespace ws {

namespace {
bool isPopupKind(uint32_t k) { return k == LUMA_KIND_POPUP || k == LUMA_KIND_TOOLTIP; }
bool isModifier(uint32_t code)
{
    return code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT || code == KEY_LEFTCTRL ||
           code == KEY_RIGHTCTRL || code == KEY_LEFTALT || code == KEY_RIGHTALT ||
           code == KEY_LEFTMETA || code == KEY_RIGHTMETA || code == KEY_CAPSLOCK;
}
uint32_t cursorForEdges(uint32_t e)
{
    bool l = e & LUMA_EDGE_LEFT, r = e & LUMA_EDGE_RIGHT, t = e & LUMA_EDGE_TOP, b = e & LUMA_EDGE_BOTTOM;
    if ((l && t) || (r && b)) return LUMA_CURSOR_RESIZE_NWSE;
    if ((r && t) || (l && b)) return LUMA_CURSOR_RESIZE_NESW;
    return (l || r) ? LUMA_CURSOR_RESIZE_EW : LUMA_CURSOR_RESIZE_NS;
}
}  // namespace

void Server::noteActivity()
{
    lastInput = now();
    if (idleReported) {
        idleReported = 0;
        sendIdle(0);
    }
    if (blanked) {
        blanked = false;
        backend->blank(false);
        compositor->damageAll();
    }
}

void Server::sendIdle(uint32_t seconds)
{
    luma_idle m{};
    m.h.type = LUMA_IDLE;
    m.seconds = seconds;
    broadcastShell(&m, sizeof(m));
}

void Server::pingCheck(Client* c)
{
    if (c->pingOut || c->dead || now() - c->lastHeard < 1000 * kMs) return;
    c->pingOut = true;
    c->pingSent = now();
    luma_header h{LUMA_PING, 0, 0};
    send(c, &h, sizeof(h));
}

// --- Pointer ---------------------------------------------------------------------------
Window* Server::windowAt(int x, int y, uint32_t* edges) const
{
    if (edges) *edges = 0;
    std::vector<Window*> order = ordered();
    for (size_t i = order.size(); i-- > 0;) {
        Window* w = order[i];
        if (w->kind == LUMA_KIND_TOOLTIP) continue;
        const Rect& r = w->rect;
        bool sizable = edges && isManaged(w) && (w->flags & LUMA_WF_RESIZABLE) &&
                       !(w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN)) &&
                       !modalChild(w);
        if (sizable && r.inflate(design::kResizeOutside).contains(x, y)) {
            int in = design::kResizeInside, c = design::kResizeCorner;
            uint32_t e = 0;
            if (x < r.x + in) e |= LUMA_EDGE_LEFT;
            if (x >= r.right() - in) e |= LUMA_EDGE_RIGHT;
            if (y < r.y + in) e |= LUMA_EDGE_TOP;
            if (y >= r.bottom() - in) e |= LUMA_EDGE_BOTTOM;
            if (e) {
                // Near a corner the border resizes in both directions.
                if (e & (LUMA_EDGE_TOP | LUMA_EDGE_BOTTOM)) {
                    if (x < r.x + c) e |= LUMA_EDGE_LEFT;
                    if (x >= r.right() - c) e |= LUMA_EDGE_RIGHT;
                }
                if (e & (LUMA_EDGE_LEFT | LUMA_EDGE_RIGHT)) {
                    if (y < r.y + c) e |= LUMA_EDGE_TOP;
                    if (y >= r.bottom() - c) e |= LUMA_EDGE_BOTTOM;
                }
                *edges = e;
                return w;
            }
        }
        if (!r.contains(x, y)) continue;
        int lx = x - r.x, ly = y - r.y;
        if (w->radius > 0 && !(w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED)) &&
            roundCoverage(lx, ly, r.w, r.h, w->radius) < 128)
            continue;                   // outside the rounded corner
        if (!w->inputRects.empty()) {
            bool in = false;
            for (const Rect& ir : w->inputRects) in = in || ir.contains(lx, ly);
            if (!in) continue;          // click-through area
        }
        return w;
    }
    return nullptr;
}

void Server::sendPointer(Window* w, uint32_t kind, uint32_t button, uint32_t clicks, uint32_t serial)
{
    luma_pointer m{};
    m.kind = kind;
    m.x = px - w->rect.x;
    m.y = py - w->rect.y;
    m.screen_x = px;
    m.screen_y = py;
    m.button = button;
    m.buttons = buttons;
    m.mods = mods;
    m.clicks = clicks;
    m.serial = serial;
    m.time_ns = now();
    sendMsg(w->client, m, LUMA_POINTER, w->id);
    if (kind == LUMA_POINTER_DOWN) pingCheck(w->client);
}

void Server::setHover(Window* w)
{
    if (w && modalChild(w)) w = nullptr;        // blocked windows are deaf
    if (hover == w) return;
    if (hover) sendPointer(hover, LUMA_POINTER_LEAVE, 0, 0, 0);
    hover = w;
    if (w) sendPointer(w, LUMA_POINTER_ENTER, 0, 0, 0);
}

void Server::pointerMoved(bool motion)
{
    if (dnd.active) {
        if (motion) dndMotion();
        updateCursor();
        scheduleFrame();
        return;
    }
    if (drag.mode != Interaction::None) {
        if (motion) dragMotion();
        updateCursor();
        return;
    }
    if (overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP) {
        setHover(nullptr);
        edgeHover = 0;
        if (motion) overviewPointer(LUMA_POINTER_MOVE, 0);
        updateCursor();
        return;
    }
    if (grab) {
        if (!isShown(grab)) {
            grab = nullptr;
        } else {
            if (motion) sendPointer(grab, LUMA_POINTER_MOVE, 0, 0, 0);
            return;
        }
    }
    uint32_t edges = 0;
    Window* w = windowAt(px, py, &edges);
    edgeHover = edges;
    setHover(edges ? nullptr : w);
    if (motion && hover) sendPointer(hover, LUMA_POINTER_MOVE, 0, 0, 0);
    updateCursor();
}

void Server::inputMotion(double dx, double dy)
{
    // Slow movements stay exact; fast ones travel further.
    double v = sqrt(dx * dx + dy * dy);
    double accel = v > 4 ? std::min(1.0 + (v - 4) * 0.06, 2.5) : 1.0;
    double k = clampv(settings.pointerSpeed, 0.1, 5.0) * accel;
    inputPosition(pointerX + dx * k, pointerY + dy * k);
}

void Server::inputPosition(double x, double y)
{
    noteActivity();
    pointerX = clampv(x, (double)screen.x, (double)screen.right() - 1);
    pointerY = clampv(y, (double)screen.y, (double)screen.bottom() - 1);
    int nx = (int)lround(pointerX), ny = (int)lround(pointerY);
    nx = clampv(nx, screen.x, screen.right() - 1);
    ny = clampv(ny, screen.y, screen.bottom() - 1);
    if (nx == px && ny == py) return;
    px = nx;
    py = ny;
    compositor->moveCursor(px, py);
    pointerMoved(true);
}

void Server::inputButton(uint32_t button, bool down)
{
    if (button < 1 || button > 5) return;
    noteActivity();
    if (settings.leftHanded && button <= 2) button = 3 - button;
    uint32_t bit = 1u << (button - 1);
    if (((buttons & bit) != 0) == down) return;
    buttons = down ? buttons | bit : buttons & ~bit;
    if (down) superTap = false;

    if (dnd.active) {
        if (!down && !buttons) dndRelease();
        return;
    }
    if (drag.mode != Interaction::None) {
        if (!down && !buttons) endDrag(false);
        return;
    }
    if (overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP) {
        overviewPointer(down ? LUMA_POINTER_DOWN : LUMA_POINTER_UP, button);
        return;
    }
    if (!down) {
        if (grab) {
            Window* g = grab;
            if (!buttons) grab = nullptr;
            sendPointer(g, LUMA_POINTER_UP, button, clickCount, lastPressSerial);
            if (!buttons) pointerMoved();
        }
        return;
    }

    Nanos t = now();
    if (button == lastClickButton && t - lastClickAt <= (Nanos)settings.doubleClickMs * kMs &&
        abs(px - lastClickX) <= 4 && abs(py - lastClickY) <= 4)
        clickCount = clickCount % 3 + 1;
    else
        clickCount = 1;
    lastClickAt = t;
    lastClickX = px;
    lastClickY = py;
    lastClickButton = button;

    if (grab) {                         // another button during a press
        lastPressSerial = ++pointerSerial;
        sendPointer(grab, LUMA_POINTER_DOWN, button, clickCount, lastPressSerial);
        return;
    }
    uint32_t edges = 0;
    Window* w = windowAt(px, py, &edges);

    // Open menus: a press elsewhere closes them and, inside the same
    // application, does nothing else.
    if (Window* pop = topPopup()) {
        if (w && w->kind == LUMA_KIND_POPUP) {
            dismissPopups(w);           // deeper submenus only
        } else {
            Client* owner = pop->client;
            dismissPopups(nullptr);
            if (!w || w->client == owner) return;
            w = windowAt(px, py, &edges);
            if (!w) return;
        }
    }
    if (!w) return;
    if (Window* blocker = modalChild(w)) {
        activate(blocker);
        flash(blocker);                 // "answer me first"
        return;
    }
    if (!isPopupKind(w->kind)) {
        if (isManaged(w)) raise(w);
        if (focusable(w)) setFocus(w);
    }
    if (edges) {
        if (button == 1) startResize(w, edges);
        return;
    }
    grab = w;
    setHover(w);
    lastPressSerial = ++pointerSerial;
    lastPressClient = w->client;
    sendPointer(w, LUMA_POINTER_DOWN, button, clickCount, lastPressSerial);
}

void Server::inputScroll(double vertical, double horizontal)
{
    noteActivity();
    if (dnd.active || drag.mode != Interaction::None || overviewMode == LUMA_OVERVIEW_ALL ||
        overviewMode == LUMA_OVERVIEW_APP)
        return;
    Window* w = grab ? grab : windowAt(px, py, nullptr);
    if (!w || modalChild(w)) return;
    double k = clampv(settings.scrollSpeed, 0.2, 20.0) * (settings.naturalScroll ? -1 : 1);
    luma_scroll m{};
    m.x = px - w->rect.x;
    m.y = py - w->rect.y;
    m.dy = (float)(-vertical * k);      // wheel away from the user = towards the start
    m.dx = (float)(horizontal * k);
    m.mods = mods;
    sendMsg(w->client, m, LUMA_SCROLL, w->id);
}

// --- Moving and resizing -------------------------------------------------------------------
void Server::startMove(Window* w)
{
    if (hover) sendPointer(hover, LUMA_POINTER_LEAVE, 0, 0, 0);
    hover = grab = nullptr;
    drag = Interaction{};
    drag.mode = Interaction::Move;
    drag.win = w;
    drag.startX = px;
    drag.startY = py;
    drag.startRect = w->rect;
    updateCursor();
}

void Server::startResize(Window* w, uint32_t edges)
{
    if (hover) sendPointer(hover, LUMA_POINTER_LEAVE, 0, 0, 0);
    hover = grab = nullptr;
    drag = Interaction{};
    drag.mode = Interaction::Resize;
    drag.win = w;
    drag.startX = px;
    drag.startY = py;
    drag.startRect = w->rect;
    drag.edges = edges;
    w->resizeEdges = edges;
    if (w->state & LUMA_STATE_SNAPPED) {        // a resized tile is an ordinary window again
        w->state &= ~LUMA_STATE_SNAPPED;
        w->snap = Snap::None;
        w->hasRestore = false;
        markInfo(w);
    }
    sendConfigure(w);
    updateCursor();
}

void Server::dragMotion()
{
    Window* w = drag.win;
    int dx = px - drag.startX, dy = py - drag.startY;
    if (drag.mode == Interaction::Resize) {
        Rect r = drag.startRect;
        if (drag.edges & LUMA_EDGE_LEFT) r.w -= dx;
        if (drag.edges & LUMA_EDGE_RIGHT) r.w += dx;
        if (drag.edges & LUMA_EDGE_TOP) r.h -= dy;
        if (drag.edges & LUMA_EDGE_BOTTOM) r.h += dy;
        // The top edge stops at the menu bar instead of hiding the title.
        if (drag.edges & LUMA_EDGE_TOP)
            r.h = std::min(r.h, drag.startRect.bottom() - workArea.y);
        r = constrainSize(w, r);
        r.x = drag.edges & LUMA_EDGE_LEFT ? drag.startRect.right() - r.w : drag.startRect.x;
        r.y = drag.edges & LUMA_EDGE_TOP ? drag.startRect.bottom() - r.h : drag.startRect.y;
        setRect(w, r, false);
        sendConfigure(w);
        return;
    }

    if ((w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_SNAPPED)) && !drag.detached) {
        if (abs(dx) < 8 && abs(dy) < 8) return;
        // Pulled off its tile: the old size comes back, and the pointer keeps
        // its relative place on the title bar.
        Rect old = w->rect;
        Rect r = constrainSize(w, w->hasRestore ? w->restore : old);
        double fx = (double)(drag.startX - old.x) / std::max(1, old.w);
        r.x = px - (int)lround(fx * r.w);
        r.y = py - (drag.startY - old.y);
        w->state &= ~(LUMA_STATE_ZOOMED | LUMA_STATE_SNAPPED);
        w->snap = Snap::None;
        w->hasRestore = false;
        drag.detached = true;
        drag.startRect = r;
        drag.startX = px;
        drag.startY = py;
        setRect(w, r, true);
        sendConfigure(w, true);
        markInfo(w);
        return;
    }
    Rect r = drag.startRect.moved(dx, dy);
    if (r.y < workArea.y) r.y = workArea.y;
    if (r.y > workArea.bottom() - design::kTitleReach) r.y = workArea.bottom() - design::kTitleReach;
    setRect(w, r, false);

    Snap s = Snap::None;
    if (settings.snap && w->kind == LUMA_KIND_NORMAL && (w->flags & LUMA_WF_RESIZABLE)) {
        const int edge = 2, corner = 96;
        bool l = px <= screen.x + edge, rt = px >= screen.right() - 1 - edge;
        bool top = py < screen.y + corner, bottom = py >= screen.bottom() - corner;
        if (l) s = top ? Snap::TopLeft : bottom ? Snap::BottomLeft : Snap::Left;
        else if (rt) s = top ? Snap::TopRight : bottom ? Snap::BottomRight : Snap::Right;
        else if (py <= screen.y + edge && (w->flags & LUMA_WF_ZOOMABLE)) s = Snap::Zoom;
    }
    if (s != drag.snap) {
        snapPreviewFrom = snapPreview;
        drag.snap = s;
        snapPreview = s == Snap::None ? Rect() : snapRect(w, s);
        snapPreviewAt = now();
        scheduleFrame();
    }
}

void Server::endDrag(bool cancel)
{
    Window* w = drag.win;
    Interaction was = drag;
    drag = Interaction{};
    snapPreview = Rect();
    snapPreviewFrom = Rect();
    scheduleFrame();
    if (!w) return;
    w->resizeEdges = 0;
    if (cancel) {
        if (was.mode == Interaction::Move && !was.detached) setRect(w, was.startRect, false);
    } else if (was.mode == Interaction::Move && was.snap != Snap::None) {
        setSnap(w, was.snap);
    }
    keepReachable(w);
    sendConfigure(w);
    markInfo(w);
    pointerMoved();
}

// --- Cursor ---------------------------------------------------------------------------------
void Server::updateCursor()
{
    uint32_t shape = LUMA_CURSOR_ARROW;
    if (dnd.active) shape = dnd.target && !dnd.status ? LUMA_CURSOR_NOT_ALLOWED : LUMA_CURSOR_GRABBING;
    else if (drag.mode == Interaction::Resize) shape = cursorForEdges(drag.edges);
    else if (drag.mode == Interaction::Move) shape = LUMA_CURSOR_ARROW;
    else if (edgeHover) shape = cursorForEdges(edgeHover);
    else if (Window* w = grab ? grab : hover) shape = w->client->responding ? w->cursor : LUMA_CURSOR_WAIT;
    if (shape == shownCursor) return;
    shownCursor = shape;
    cursorFrame = 0;
    applyCursor();
}

// --- Keyboard -------------------------------------------------------------------------------
Window* Server::keyTarget() const
{
    if (locked) return focus && rootOf(focus)->kind == LUMA_KIND_LOCK ? focus : nullptr;
    for (size_t i = stack.size(); i-- > 0;) {   // an open menu that wants the keyboard
        Window* p = stack[i];
        if (p->kind == LUMA_KIND_POPUP && (p->flags & LUMA_WF_GRAB) && isShown(p)) return p;
    }
    return focus;
}

void Server::sendKey(Window* w, uint32_t code, uint32_t down)
{
    int id = activeLayouts.empty() ? 0 : activeLayouts[(size_t)layout % activeLayouts.size()];
    KeyMapping k = translateKey(id, code, mods, capsLock);
    luma_key m{};
    m.down = down;
    m.code = code;
    m.sym = k.sym;
    m.base = k.base;
    m.mods = mods;
    if (down) memcpy(m.text, k.text, sizeof(m.text));
    sendMsg(w->client, m, LUMA_KEY, w->id);
    if (down == 1) pingCheck(w->client);
}

void Server::updateLeds()
{
    if (backend) backend->setLeds(capsLock ? INPUT_LED_CAPS : 0);
}

void Server::setLayout(int index)
{
    if (activeLayouts.empty()) return;
    int n = (int)activeLayouts.size();
    index = ((index % n) + n) % n;
    if (index == layout) return;
    layout = index;
    sendLayout();
}

void Server::sendLayout(Client* only)
{
    luma_layout m{};
    m.h.type = LUMA_INFO_LAYOUT;
    m.current = (uint32_t)layout;
    m.count = (uint32_t)std::min<size_t>(activeLayouts.size(), 8);
    for (uint32_t i = 0; i < m.count; i++) {
        const char* id = layoutId(activeLayouts[i]);
        for (int k = 0; k < 7 && id[k]; k++) m.names[i][k] = (char)(id[k] >= 'a' && id[k] <= 'z' ? id[k] - 32 : id[k]);
    }
    if (only) send(only, &m, sizeof(m));
    else broadcastShell(&m, sizeof(m));
}

void Server::inputKey(uint32_t code, bool down)
{
    if (code == 0 || code > KEY_CODE_MAX) return;
    noteActivity();
    if ((keyDown[code] != 0) == down) return;   // our own repeat timer does repeats
    keyDown[code] = down;

    uint32_t m = 0;
    if (keyDown[KEY_LEFTSHIFT] || keyDown[KEY_RIGHTSHIFT]) m |= LUMA_MOD_SHIFT;
    if (keyDown[KEY_LEFTCTRL] || keyDown[KEY_RIGHTCTRL]) m |= LUMA_MOD_CTRL;
    if (keyDown[KEY_LEFTALT]) m |= LUMA_MOD_ALT;
    if (keyDown[KEY_RIGHTALT]) m |= LUMA_MOD_ALTGR;
    if (keyDown[KEY_LEFTMETA] || keyDown[KEY_RIGHTMETA]) m |= LUMA_MOD_SUPER;
    if (code == KEY_CAPSLOCK && down) {
        capsLock = !capsLock;
        updateLeds();
    }
    if (capsLock) m |= LUMA_MOD_CAPS;
    mods = m;
    uint32_t held = m & (LUMA_MOD_SHIFT | LUMA_MOD_CTRL | LUMA_MOD_ALT | LUMA_MOD_SUPER);

    // Layout switch on a pure modifier chord: armed when the chord is complete,
    // fired when it is released without any other key in between.
    uint32_t chord = settings.switchKey == "ctrl_shift" ? (LUMA_MOD_CTRL | LUMA_MOD_SHIFT)
                     : settings.switchKey == "alt_shift" ? (LUMA_MOD_ALT | LUMA_MOD_SHIFT) : 0;
    if (down) {
        layoutArmed = chord && isModifier(code) && held == chord;
    } else if (layoutArmed && isModifier(code)) {
        layoutArmed = false;
        setLayout(layout + 1);
    }
    bool eaten = false;
    if (down && settings.switchKey == "super_space" && code == KEY_SPACE && held == LUMA_MOD_SUPER) {
        setLayout(layout + 1);
        eaten = true;
    }

    // Tapping Super alone is a hotkey of its own.
    bool meta = code == KEY_LEFTMETA || code == KEY_RIGHTMETA;
    if (down) {
        superTap = meta && held == LUMA_MOD_SUPER;
    } else if (meta && superTap && !locked) {
        superTap = false;
        for (Hotkey& hk : hotkeys) {
            if (hk.code != KEY_LEFTMETA || hk.mods != 0) continue;
            luma_shell_hotkey e{};
            e.id = hk.id, e.code = hk.code, e.mods = 0, e.down = 1;
            sendMsg(hk.client, e, LUMA_HOTKEY, 0);
            e.down = 0;
            sendMsg(hk.client, e, LUMA_HOTKEY, 0);
        }
    }

    if (!eaten) eaten = globalShortcut(code, down);
    if (down) {
        keyEaten[code] = eaten;
        if (eaten) {
            if (repeatCode) repeatCode = 0;
            return;
        }
    } else if (keyEaten[code]) {
        keyEaten[code] = 0;
        return;
    }

    Window* target = keyTarget();
    if (down) {
        if (!isModifier(code)) {
            repeatCode = code;
            repeatAt = now() + (Nanos)clampv(settings.repeatDelay, 100, 2000) * kMs;
        }
    } else if (code == repeatCode) {
        repeatCode = 0;
    }
    if (target) sendKey(target, code, down ? 1 : 0);
}

bool Server::globalShortcut(uint32_t code, bool down)
{
    uint32_t m = mods & (LUMA_MOD_SHIFT | LUMA_MOD_CTRL | LUMA_MOD_ALT | LUMA_MOD_SUPER);
    if (locked) return false;           // nothing global reaches past the lock screen

    if (down && code == KEY_ESC) {
        if (dnd.active) {
            dndEnd(0);
            return true;
        }
        if (drag.mode != Interaction::None) {
            endDrag(true);
            return true;
        }
    }
    if (switcherOn) {
        if (!down) {
            if (code == KEY_LEFTALT) switcherEnd(true);
            return false;
        }
        if (code == KEY_TAB || code == KEY_RIGHT) switcherStep(m & LUMA_MOD_SHIFT ? -1 : 1);
        else if (code == KEY_LEFT) switcherStep(-1);
        else if (code == KEY_ESC) switcherEnd(false);
        return !isModifier(code);
    }
    if (overviewKey(code, down)) return true;

    // Hotkeys of the shell win over the built-in ones.
    bool consumed = false;
    for (Hotkey& hk : hotkeys) {
        if (hk.code != code || (hk.code == KEY_LEFTMETA && hk.mods == 0)) continue;
        if (down ? hk.mods != m : !hk.held) continue;
        hk.held = down;
        luma_shell_hotkey e{};
        e.id = hk.id, e.code = hk.code, e.mods = hk.mods, e.down = down;
        sendMsg(hk.client, e, LUMA_HOTKEY, 0);
        consumed = true;
    }
    if (consumed) return true;
    if (!down) return false;

    if (code == KEY_ESC && topPopup()) {
        dismissPopup(topPopup());       // one menu level per press
        return true;
    }
    if (code == KEY_TAB && (m == LUMA_MOD_ALT || m == (LUMA_MOD_ALT | LUMA_MOD_SHIFT))) {
        switcherList.clear();
        for (size_t i = stack.size(); i-- > 0;) {
            Window* w = stack[i];
            bool top = w->kind == LUMA_KIND_NORMAL || (w->kind == LUMA_KIND_DIALOG && !w->parent);
            if (top && w->mapped && w->buffer && focusable(w)) switcherList.push_back(w);
        }
        if (switcherList.empty()) return true;
        switcherOn = true;
        switcherIndex = 0;
        // Start from the key window so that one Tab reaches the previous one.
        for (size_t i = 0; i < switcherList.size(); i++)
            if (focus && rootOf(focus) == switcherList[i]) switcherIndex = i;
        sendSwitcher(1);
        switcherStep(m & LUMA_MOD_SHIFT ? -1 : 1);
        return true;
    }

    Window* w = focus ? rootOf(focus) : nullptr;
    if (w && !isManaged(w)) w = nullptr;
    if (code == KEY_F4 && m == LUMA_MOD_ALT) {
        // Ask the foreground window. Its own close handler may need to
        // confirm unsaved changes. Never close a parent behind a modal.
        if (Window* popup = topPopup()) dismissPopup(popup);
        else if (focus && focus->kind == LUMA_KIND_DIALOG) {
            if (focus->flags & LUMA_WF_CLOSABLE) closeRequest(focus);
        } else if (w && (w->flags & LUMA_WF_CLOSABLE)) closeRequest(w);
        return true;
    }
    if (m == LUMA_MOD_SUPER) {
        Snap cur = !w ? Snap::None : (w->state & LUMA_STATE_ZOOMED) ? Snap::Zoom
                   : (w->state & LUMA_STATE_SNAPPED) ? w->snap : Snap::None;
        switch (code) {
        case KEY_LEFT:
            if (!w) return true;
            setSnap(w, cur == Snap::Right ? Snap::None : cur == Snap::TopRight ? Snap::TopLeft
                       : cur == Snap::BottomRight ? Snap::BottomLeft : Snap::Left);
            return true;
        case KEY_RIGHT:
            if (!w) return true;
            setSnap(w, cur == Snap::Left ? Snap::None : cur == Snap::TopLeft ? Snap::TopRight
                       : cur == Snap::BottomLeft ? Snap::BottomRight : Snap::Right);
            return true;
        case KEY_UP:
            if (!w) return true;
            if (cur == Snap::Left) setSnap(w, Snap::TopLeft);
            else if (cur == Snap::Right) setSnap(w, Snap::TopRight);
            else if (cur == Snap::BottomLeft) setSnap(w, Snap::Left);
            else if (cur == Snap::BottomRight) setSnap(w, Snap::Right);
            else setSnap(w, Snap::Zoom);
            return true;
        case KEY_DOWN:
            if (!w) return true;
            if (cur == Snap::Zoom) setSnap(w, Snap::None);
            else if (cur == Snap::Left) setSnap(w, Snap::BottomLeft);
            else if (cur == Snap::Right) setSnap(w, Snap::BottomRight);
            else if (cur == Snap::TopLeft) setSnap(w, Snap::Left);
            else if (cur == Snap::TopRight) setSnap(w, Snap::Right);
            else if (cur == Snap::None) setMinimized(w, true);
            return true;
        case KEY_D: setOverview(overviewMode == LUMA_OVERVIEW_DESKTOP ? LUMA_OVERVIEW_OFF : LUMA_OVERVIEW_DESKTOP);
            return true;
        default: break;
        }
    }
    if (m == (LUMA_MOD_CTRL | LUMA_MOD_ALT)) {
        switch (code) {
        case KEY_LEFT: if (workspace > 0) setWorkspace(workspace - 1); return true;
        case KEY_RIGHT: if (workspace + 1 < workspaceCount) setWorkspace(workspace + 1); return true;
        case KEY_UP: setOverview(overviewMode == LUMA_OVERVIEW_ALL ? LUMA_OVERVIEW_OFF : LUMA_OVERVIEW_ALL);
            return true;
        case KEY_DOWN: setOverview(overviewMode == LUMA_OVERVIEW_APP ? LUMA_OVERVIEW_OFF : LUMA_OVERVIEW_APP);
            return true;
        default: break;
        }
    }
    if (m == (LUMA_MOD_CTRL | LUMA_MOD_ALT | LUMA_MOD_SHIFT) && w) {
        // Take the window along to the neighbouring workspace.
        uint32_t to = workspace;
        if (code == KEY_LEFT && workspace > 0) to = workspace - 1;
        else if (code == KEY_RIGHT && workspace + 1 < workspaceCount) to = workspace + 1;
        else return code == KEY_LEFT || code == KEY_RIGHT;
        if (!(w->flags & LUMA_WF_ALL_WORKSPACES)) {
            w->workspace = to;
            sendConfigure(w);
            markInfo(w);
        }
        setWorkspace(to);
        activate(w);
        return true;
    }
    return false;
}

void Server::sendSwitcher(uint32_t action)
{
    luma_switcher m{};
    m.h.type = LUMA_SWITCHER;
    m.h.window = switcherIndex < switcherList.size() ? switcherList[switcherIndex]->gid : 0;
    m.action = action;
    broadcastShell(&m, sizeof(m));
}

void Server::switcherStep(int dir)
{
    if (switcherList.empty()) return;
    size_t n = switcherList.size();
    switcherIndex = (switcherIndex + n + (size_t)(dir > 0 ? 1 : n - 1)) % n;
    sendSwitcher(dir > 0 ? 2 : 3);
}

void Server::switcherEnd(bool commit)
{
    if (!switcherOn) return;
    Window* chosen = switcherIndex < switcherList.size() ? switcherList[switcherIndex] : nullptr;
    sendSwitcher(commit ? 4 : 5);
    switcherOn = false;
    switcherList.clear();
    if (commit && chosen) activate(chosen);
}

void Server::windowGoneFromInput(Window* w)
{
    if (hover == w) hover = nullptr;
    if (grab == w) grab = nullptr;
    if (drag.win == w) {
        drag = Interaction{};
        snapPreview = Rect();
        w->resizeEdges = 0;
    }
    for (size_t i = 0; i < switcherList.size(); i++) {
        if (switcherList[i] != w) continue;
        switcherList.erase(switcherList.begin() + (long)i);
        if (switcherIndex > i) switcherIndex--;
        if (switcherList.empty()) switcherEnd(false);
        else if (switcherIndex >= switcherList.size()) switcherIndex = 0;
        break;
    }
}

}  // namespace ws
