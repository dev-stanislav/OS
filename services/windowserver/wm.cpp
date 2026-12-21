// Window management: stacking, focus, placement, states, workspaces and the
// animated presentation of all of it.
#include <algorithm>

#include <base/system.h>

#include "compositor.h"
#include "server.h"

namespace ws {

namespace {
enum Layer { LDesktop, LNormal, LDock, LPanel, LFull, LPopup, LOverlay, LNotification, LLock };
bool isPopupKind(uint32_t k) { return k == LUMA_KIND_POPUP || k == LUMA_KIND_TOOLTIP; }
bool isShellKind(uint32_t k) { return k >= LUMA_KIND_DESKTOP; }
}  // namespace

Window* Server::rootOf(Window* w) const
{
    while (w && w->parent) w = w->parent;
    return w;
}

bool Server::isManaged(const Window* w) const
{
    return w->kind == LUMA_KIND_NORMAL || w->kind == LUMA_KIND_DIALOG || w->kind == LUMA_KIND_UTILITY;
}

bool Server::focusable(const Window* w) const
{
    return !(w->flags & LUMA_WF_NO_FOCUS) && w->kind != LUMA_KIND_TOOLTIP &&
           w->kind != LUMA_KIND_POPUP && w->kind != LUMA_KIND_NOTIFICATION;
}

bool Server::isShown(const Window* w) const
{
    const Window* root = w;
    for (const Window* p = w; p; p = p->parent) {
        if (!p->mapped || !p->buffer || p->dismissed || (p->state & LUMA_STATE_MINIMIZED)) return false;
        root = p;
    }
    if (locked || root->kind == LUMA_KIND_LOCK) return locked && root->kind == LUMA_KIND_LOCK;
    if (isShellKind(root->kind)) return true;
    if (showDesktop) return false;
    return root->workspace == workspace || (root->flags & LUMA_WF_ALL_WORKSPACES);
}

int Server::layerOf(const Window* w) const
{
    const Window* root = w;
    while (root->parent) root = root->parent;
    int layer = LNormal;
    switch (root->kind) {
    case LUMA_KIND_DESKTOP: layer = LDesktop; break;
    case LUMA_KIND_DOCK: layer = LDock; break;
    case LUMA_KIND_PANEL: layer = LPanel; break;
    case LUMA_KIND_OVERLAY: layer = LOverlay; break;
    case LUMA_KIND_NOTIFICATION: layer = LNotification; break;
    case LUMA_KIND_LOCK: layer = LLock; break;
    default: break;
    }
    // A full-screen window covers dock and menu bar while it is the front one.
    if (layer == LNormal && (root->state & LUMA_STATE_FULLSCREEN)) {
        for (size_t i = stack.size(); i-- > 0;) {
            const Window* x = stack[i];
            if (isPopupKind(x->kind) || !isShown(x)) continue;
            const Window* xr = x;
            while (xr->parent) xr = xr->parent;
            if (isShellKind(xr->kind)) continue;
            if (xr == root) layer = LFull;
            break;
        }
    }
    if (isPopupKind(w->kind) && layer < LPopup) layer = LPopup;
    return layer;
}

std::vector<Window*> Server::ordered() const
{
    std::vector<Window*> out;
    for (Window* w : stack)
        if (isShown(w)) out.push_back(w);
    std::stable_sort(out.begin(), out.end(),
                     [this](Window* a, Window* b) { return layerOf(a) < layerOf(b); });
    return out;
}

Window* Server::modalChild(Window* w) const
{
    for (Window* c : w->children)
        if (c->mapped && c->kind == LUMA_KIND_DIALOG && (c->flags & LUMA_WF_MODAL) && !c->dismissed) {
            Window* deeper = modalChild(c);
            return deeper ? deeper : c;
        }
    return nullptr;
}

// --- Geometry -------------------------------------------------------------------
Rect Server::constrainSize(const Window* w, Rect r) const
{
    int minW = w->minW > 1 ? w->minW : 1, minH = w->minH > 1 ? w->minH : 1;
    if (r.w < minW) r.w = minW;
    if (r.h < minH) r.h = minH;
    if (w->maxW >= minW && r.w > w->maxW) r.w = w->maxW;
    if (w->maxH >= minH && r.h > w->maxH) r.h = w->maxH;
    r.w = clampv(r.w, 1, kMaxBufferSide);
    r.h = clampv(r.h, 1, kMaxBufferSide);
    return r;
}

void Server::keepReachable(Window* w)
{
    if (!isManaged(w) || (w->state & LUMA_STATE_FULLSCREEN)) return;
    Rect r = w->rect;
    const Rect& a = workArea;
    if (r.x > a.right() - design::kMinVisible) r.x = a.right() - design::kMinVisible;
    if (r.right() < a.x + design::kMinVisible) r.x = a.x + design::kMinVisible - r.w;
    if (r.y > a.bottom() - design::kTitleReach) r.y = a.bottom() - design::kTitleReach;
    if (r.y < a.y) r.y = a.y;           // the title bar never hides under the menu bar
    if (r != w->rect) setRect(w, r, false);
}

void Server::placePopup(Window* w)
{
    if (!w->parent) return;
    const Rect& p = w->parent->rect;
    Rect a = w->anchor.moved(p.x, p.y);
    int pw = w->rect.w, ph = w->rect.h, x = a.x, y = a.bottom();
    const Rect& s = screen;
    switch (w->side) {
    case LUMA_ABOVE:
        y = a.y - ph;
        if (y < s.y && a.bottom() + ph <= s.bottom()) y = a.bottom();
        break;
    case LUMA_RIGHT:
        x = a.right(), y = a.y;
        if (x + pw > s.right() && a.x - pw >= s.x) x = a.x - pw;
        break;
    case LUMA_LEFT:
        x = a.x - pw, y = a.y;
        if (x < s.x && a.right() + pw <= s.right()) x = a.right();
        break;
    default:
        if (y + ph > s.bottom() && a.y - ph >= s.y) y = a.y - ph;
        break;
    }
    // Slide what still sticks out; the top-left corner wins on tiny screens.
    if (x + pw > s.right()) x = s.right() - pw;
    if (y + ph > s.bottom()) y = s.bottom() - ph;
    if (x < s.x) x = s.x;
    if (y < s.y) y = s.y;
    Rect r(x, y, pw, ph);
    if (r != w->rect) {
        w->rect = r;
        w->movedAt = now();
        settleAt = now() + 130 * kMs;
        scheduleFrame();
    }
}

void Server::place(Window* w)
{
    const Rect& a = workArea;
    Rect r = w->rect;
    switch (w->kind) {
    case LUMA_KIND_POPUP:
    case LUMA_KIND_TOOLTIP: placePopup(w); w->placed = true; return;
    case LUMA_KIND_DIALOG:
        if (!w->userPlaced) {
            Rect over = w->parent ? w->parent->rect : a;
            r.x = over.x + (over.w - r.w) / 2;
            // Over a window: a little above the middle, where the eye rests.
            r.y = over.y + (over.h - r.h) * (w->parent ? 2 : 2) / 5;
        }
        break;
    case LUMA_KIND_UTILITY:
        if (!w->userPlaced) {
            Rect by = w->parent ? w->parent->rect : a;
            r.x = by.right() + 12;
            r.y = by.y + 48;
            if (r.right() > a.right()) r.x = a.right() - r.w - 12;
        }
        break;
    case LUMA_KIND_NORMAL:
        if (!w->userPlaced) {
            int others = 0;
            for (Window* o : stack)
                if (o != w && o->kind == LUMA_KIND_NORMAL && o->placed && !o->userPlaced) others++;
            if (!others) cascade = 0;
            int cx = a.x + (a.w - r.w) / 2, cy = a.y + (a.h - r.h) / 2;
            r.x = cx + cascade * design::kCascadeStep;
            r.y = cy + cascade * design::kCascadeStep;
            if (r.right() > a.right() || r.bottom() > a.bottom()) {
                cascade = 0;            // start again near the top-left corner
                r.x = a.x + design::kCascadeStep;
                r.y = a.y + design::kCascadeStep;
            }
            if (r.x < a.x) r.x = a.x;
            if (r.y < a.y) r.y = a.y;
            cascade++;
        }
        break;
    default:
        if (!w->userPlaced) r.x = screen.x, r.y = screen.y;
        break;
    }
    w->rect = r;
    w->placed = true;
    keepReachable(w);
}

Rect Server::snapRect(const Window* w, Snap s) const
{
    const Rect& a = workArea;
    int hw = a.w / 2, hh = a.h / 2;
    Rect r = a;
    switch (s) {
    case Snap::Left: r = Rect(a.x, a.y, hw, a.h); break;
    case Snap::Right: r = Rect(a.x + hw, a.y, a.w - hw, a.h); break;
    case Snap::TopLeft: r = Rect(a.x, a.y, hw, hh); break;
    case Snap::TopRight: r = Rect(a.x + hw, a.y, a.w - hw, hh); break;
    case Snap::BottomLeft: r = Rect(a.x, a.y + hh, hw, a.h - hh); break;
    case Snap::BottomRight: r = Rect(a.x + hw, a.y + hh, a.w - hw, a.h - hh); break;
    default: break;
    }
    // A window that cannot be this small keeps its edge and overlaps the rest.
    Rect c = constrainSize(w, r);
    bool right = s == Snap::Right || s == Snap::TopRight || s == Snap::BottomRight;
    bool bottom = s == Snap::BottomLeft || s == Snap::BottomRight;
    if (s == Snap::Zoom || s == Snap::None) {
        c.x = a.x + (a.w - c.w) / 2;
        c.y = a.y + (c.h < a.h ? (a.h - c.h) / 2 : 0);
    } else {
        if (right) c.x = r.right() - c.w;
        if (bottom) c.y = r.bottom() - c.h;
    }
    return c;
}

void Server::setRect(Window* w, const Rect& r, bool withAnimation)
{
    if (r == w->rect) return;
    Present from = presentation(w, now());
    w->rect = r;
    w->movedAt = now();
    settleAt = now() + 130 * kMs;       // then the blurred materials come back
    markInfo(w);
    for (Window* c : w->children)
        if (isPopupKind(c->kind) && !c->userPlaced) placePopup(c);
    if (withAnimation && w->mapped) animate(w, from, design::kGeometryMs, Curve::Standard);
    scheduleFrame();
}

uint32_t Server::stateBits(const Window* w) const
{
    uint32_t s = w->state & (LUMA_STATE_MINIMIZED | LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN |
                             LUMA_STATE_SNAPPED);
    if (focus == w) s |= LUMA_STATE_FOCUSED;
    if (drag.mode == Interaction::Resize && drag.win == w) s |= LUMA_STATE_RESIZING;
    if (w->visible) s |= LUMA_STATE_VISIBLE;
    if (modalChild(const_cast<Window*>(w))) s |= LUMA_STATE_BLOCKED;
    return s;
}

void Server::sendConfigure(Window* w, bool force)
{
    uint32_t st = stateBits(w);
    bool sizeChanged = w->rect.w != w->cfgRect.w || w->rect.h != w->cfgRect.h;
    bool same = st == w->cfgState && w->workspace == w->cfgWorkspace;
    if (!force) {
        if (same && w->rect == w->cfgRect) {
            w->cfgPending = false;
            return;
        }
        // While it is being moved only the end position is worth an event.
        if (same && !sizeChanged && drag.mode == Interaction::Move && drag.win == w) return;
        // One size at a time: the next one goes out when the client has drawn
        // the previous (or has been silent for a quarter of a second).
        if (sizeChanged && w->buffer && w->ackSerial < w->sizeSerial &&
            now() - w->cfgSentAt < 250 * kMs) {
            w->cfgPending = true;
            return;
        }
    }
    luma_configure m{};
    m.serial = ++w->cfgSerial;
    m.state = st;
    m.rect = w->rect.luma();
    m.workspace = w->workspace;
    if (sizeChanged || force) w->sizeSerial = w->cfgSerial;
    w->cfgRect = w->rect;
    w->cfgState = st;
    w->cfgWorkspace = w->workspace;
    w->cfgSentAt = now();
    w->cfgPending = false;
    sendMsg(w->client, m, LUMA_CONFIGURE, w->id);
}

// --- Animation --------------------------------------------------------------------
int Server::motionMs(int ms) const
{
    if (settings.quality == 0) return 0;
    return settings.reduceMotion ? design::kReducedMs : ms;
}

Present Server::target(const Window* w) const
{
    Present p;
    p.r = RectF(w->rect);
    if (w->state & LUMA_STATE_MINIMIZED) {
        // Uniform scale into the icon (or, without a dock, the bottom centre).
        Rect icon = w->hasIconRect ? w->iconRect
                                   : Rect(screen.x + screen.w / 2 - 24, screen.bottom() - 56, 48, 48);
        float s = std::min((float)icon.w / (float)std::max(1, w->rect.w),
                           (float)icon.h / (float)std::max(1, w->rect.h));
        float tw = (float)w->rect.w * s, th = (float)w->rect.h * s;
        p.r = RectF((float)icon.x + ((float)icon.w - tw) / 2, (float)icon.y + ((float)icon.h - th) / 2, tw, th);
        p.opacity = 0;
        return p;
    }
    const Window* root = w;
    while (root->parent) root = root->parent;
    if (isShellKind(root->kind)) return p;
    bool sticky = root->flags & LUMA_WF_ALL_WORKSPACES;
    if (!sticky && root->workspace != workspace) {
        p.r.x += (float)(root->workspace < workspace ? -screen.w : screen.w);
        return p;
    }
    if (showDesktop) {
        // Out through the nearer side.
        bool left = root->rect.x + root->rect.w / 2 < screen.x + screen.w / 2;
        p.r.x += (float)(left ? -(root->rect.right() - screen.x) - 40 : screen.right() - root->rect.x + 40);
        return p;
    }
    bool has = false;
    Present o = overviewTarget(w, &has);
    return has ? o : p;
}

bool Server::animating(const Window* w, Nanos t) const
{
    return w->animDur && t < w->animStart + w->animDur;
}

Present Server::presentation(const Window* w, Nanos t) const
{
    Present to = target(w);
    if (!animating(w, t)) return to;
    double lin = (double)(t - w->animStart) / (double)w->animDur;
    float u = (float)ease(w->animCurve, lin);
    Present p;
    p.r = mix(w->animFrom.r, to.r, u);
    p.opacity = mixf(w->animFrom.opacity, to.opacity, u);
    if (w->animArc) {
        // Minimise: the centre sinks late, like something sliding over an edge;
        // the picture fades only at the very end (and appears at once on the way back).
        float uy = to.opacity < w->animFrom.opacity ? u * u : 1 - (1 - u) * (1 - u);
        float cy = mixf(w->animFrom.r.y + w->animFrom.r.h / 2, to.r.y + to.r.h / 2, uy);
        p.r.y = cy - p.r.h / 2;
        float fade = 80.0f / (float)design::kMinimizeMs;
        float k = to.opacity < w->animFrom.opacity ? clampv(((float)lin - (1 - fade)) / fade, 0.0f, 1.0f)
                                                   : clampv((float)lin / fade, 0.0f, 1.0f);
        p.opacity = mixf(w->animFrom.opacity, to.opacity, k);
    }
    return p;
}

void Server::animate(Window* w, const Present& from, int ms, Curve curve)
{
    w->animArc = false;
    int dur = (w->flags & LUMA_WF_NO_ANIMATION) ? 0 : motionMs(ms);
    if (dur <= 0) {
        w->animDur = 0;
        scheduleFrame();
        return;
    }
    w->animFrom = from;
    if (settings.reduceMotion) {
        // No movement: the window is at its place at once and only fades.
        Present to = target(w);
        bool sameOpacity = fabsf(from.opacity - to.opacity) < 0.01f;
        w->animFrom.r = to.r;
        if (sameOpacity) w->animFrom.opacity = to.opacity * 0.4f;
    }
    w->animStart = now();
    w->animDur = (Nanos)dur * kMs;
    w->animCurve = curve;
    scheduleFrame();
}

void Server::flash(Window* w)
{
    w->flashStart = now();
    scheduleFrame();
}

void Server::makeGhost(Window* w)
{
    if (!w->buffer || locked || (w->flags & LUMA_WF_NO_ANIMATION)) return;
    int ms = design::kCloseMs;
    Present from = presentation(w, now()), to = from;
    to.opacity = 0;
    switch (w->kind) {
    case LUMA_KIND_POPUP:
    case LUMA_KIND_TOOLTIP: ms = design::kMenuCloseMs; break;
    case LUMA_KIND_OVERLAY: ms = design::kOverlayCloseMs; break;
    case LUMA_KIND_NOTIFICATION:
        ms = design::kNotificationCloseMs;
        to.r.x += 24;
        break;
    case LUMA_KIND_NORMAL:
    case LUMA_KIND_DIALOG:
    case LUMA_KIND_UTILITY: to.r = from.r.scaledAboutCentre(design::kCloseScale); break;
    default: return;                    // desktop, dock, menu bar, lock: no effect
    }
    if (settings.reduceMotion) to.r = from.r;
    ms = motionMs(ms);
    if (ms <= 0 || from.opacity <= 0.01f) return;
    auto g = std::make_unique<Ghost>();
    g->image = compositor->snapshot(w);
    if (!g->image.pixels) return;
    g->key = kKeyGhost | nextGhost++;
    g->from = from;
    g->to = to;
    g->start = now();
    g->dur = (Nanos)ms * kMs;
    g->curve = Curve::Accelerate;
    g->layer = layerOf(w);
    g->workspace = w->workspace;
    ghosts.push_back(std::move(g));
    scheduleFrame();
}

// --- Stacking and focus --------------------------------------------------------------
void Server::raise(Window* w)
{
    Window* root = rootOf(w);
    // The whole family moves, children above their parents; the application's
    // utility windows stay above its other windows.
    std::vector<Window*> group, rest;
    std::function<bool(Window*)> inFamily = [&](Window* x) {
        for (Window* p = x; p; p = p->parent)
            if (p == root) return true;
        return false;
    };
    std::vector<Window*> utilities;
    for (Window* x : stack) {
        if (inFamily(x)) group.push_back(x);
        else if (x->kind == LUMA_KIND_UTILITY && x->client == root->client && isManaged(root) &&
                 !x->parent)
            utilities.push_back(x);
        else rest.push_back(x);
    }
    // Parents first: a stable sort by depth keeps siblings in their order.
    auto depth = [](Window* x) {
        int d = 0;
        for (Window* p = x->parent; p; p = p->parent) d++;
        return d;
    };
    std::stable_sort(group.begin(), group.end(), [&](Window* a, Window* b) { return depth(a) < depth(b); });
    rest.insert(rest.end(), group.begin(), group.end());
    rest.insert(rest.end(), utilities.begin(), utilities.end());
    if (rest != stack) {
        stack.swap(rest);
        orderDirty = infoDirty = true;
        scheduleFrame();
    }
}

void Server::setFocus(Window* w)
{
    if (w) {
        if (Window* m = modalChild(w)) w = m;
        if (locked && rootOf(w)->kind != LUMA_KIND_LOCK) return;
    }
    if (focus == w) return;
    Window* old = focus;
    focus = w;
    repeatCode = 0;
    if (old) {
        sendConfigure(old);
        markInfo(old);
        if (old->parent) markInfo(rootOf(old));
    }
    if (w) {
        sendConfigure(w);
        markInfo(w);
        // The application owning the key window is the active one; panels,
        // launcher and menus do not take that role away.
        if ((isManaged(w) || w->kind == LUMA_KIND_DESKTOP) && activeClient != w->client) {
            markApp(activeClient);
            activeClient = w->client;
            markApp(activeClient);
        }
    }
    // Menus belong to the window that had the keyboard.
    Window* keepRoot = w ? rootOf(w) : nullptr;
    for (size_t i = stack.size(); i-- > 0;) {
        if (i >= stack.size()) continue;
        Window* p = stack[i];
        if (p->kind == LUMA_KIND_POPUP && p->mapped && !p->dismissed && rootOf(p) != keepRoot)
            dismissPopup(p);
    }
    scheduleFrame();                    // active and inactive shadows differ
}

void Server::focusBest()
{
    std::vector<Window*> order = ordered();
    Window* desktop = nullptr;
    for (size_t i = order.size(); i-- > 0;) {
        Window* w = order[i];
        if (!focusable(w)) continue;
        if (w->kind == LUMA_KIND_DESKTOP) {
            desktop = w;
            continue;
        }
        if (isManaged(w) || w->kind == LUMA_KIND_OVERLAY || w->kind == LUMA_KIND_LOCK) {
            setFocus(w);
            return;
        }
    }
    setFocus(desktop);
}

void Server::activate(Window* w)
{
    if (locked && rootOf(w)->kind != LUMA_KIND_LOCK) return;
    Window* root = rootOf(w);
    if (overviewMode != LUMA_OVERVIEW_OFF) setOverview(LUMA_OVERVIEW_OFF);
    if (showDesktop && isManaged(root)) {
        std::vector<std::pair<Window*, Present>> from;
        for (Window* x : stack)
            if (isManaged(rootOf(x)) && x->mapped) from.push_back({x, presentation(x, now())});
        showDesktop = false;
        for (auto& f : from) animate(f.first, f.second, design::kOverviewMs, Curve::Decelerate);
    }
    if (root->state & LUMA_STATE_MINIMIZED) setMinimized(root, false);
    if (isManaged(root) && !(root->flags & LUMA_WF_ALL_WORKSPACES) && root->workspace != workspace)
        setWorkspace(root->workspace);
    raise(w);
    if (Window* m = modalChild(root)) {
        raise(m);
        w = m;
    }
    if (focusable(w)) setFocus(w);
    pointerMoved();
}

void Server::mapWindow(Window* w)
{
    if (w->mapped) return;
    w->mapped = true;
    w->dismissed = false;
    bool first = !w->everShown;
    w->everShown = true;
    if (first && isPopupKind(w->kind) && !w->userPlaced) placePopup(w);
    raise(w);

    Present to = target(w), from = to;
    from.opacity = 0;
    int ms = 0;
    switch (w->kind) {
    case LUMA_KIND_NORMAL:
    case LUMA_KIND_DIALOG:
    case LUMA_KIND_UTILITY:
        from.r = to.r.scaledAboutCentre(design::kOpenScale);
        ms = design::kOpenMs;
        break;
    case LUMA_KIND_POPUP:
        // Menus drop 4 px from their origin; submenus only fade.
        if (!(w->parent && w->parent->kind == LUMA_KIND_POPUP)) from.r.y -= 4;
        ms = design::kMenuOpenMs;
        break;
    case LUMA_KIND_TOOLTIP: ms = design::kMenuOpenMs; break;
    case LUMA_KIND_OVERLAY:
        // What stands on the dock rises, what hangs from the menu bar falls.
        from.r.y += w->rect.y + w->rect.h / 2 > screen.y + screen.h / 2 ? 12 : -8;
        ms = design::kOverlayOpenMs;
        break;
    case LUMA_KIND_NOTIFICATION:
        from.r.x += 24;
        ms = design::kNotificationOpenMs;
        break;
    default: break;
    }
    if (ms) animate(w, from, ms, Curve::Decelerate);

    if (focusable(w) && (isManaged(w) || w->kind == LUMA_KIND_OVERLAY || w->kind == LUMA_KIND_LOCK)) {
        if (isShown(w)) setFocus(w);
    } else if (w->kind == LUMA_KIND_DESKTOP && !focus && focusable(w)) {
        setFocus(w);
    }
    if (w->parent) sendConfigure(w->parent);    // BLOCKED may have changed
    if (isShellKind(w->kind)) updateWorkArea();
    markInfo(w);
    markApp(w->client);
    orderDirty = infoDirty = true;
    if (isManaged(w)) overviewRelayout();
    pointerMoved();
    scheduleFrame();
}

void Server::unmapWindow(Window* w, bool withAnimation)
{
    if (!w->mapped) return;
    for (size_t i = w->children.size(); i-- > 0;)
        if (i < w->children.size() && w->children[i]->kind == LUMA_KIND_POPUP)
            dismissPopup(w->children[i]);
    if (withAnimation && isShown(w)) makeGhost(w);
    w->mapped = false;
    w->visible = false;
    w->animDur = 0;
    windowGoneFromInput(w);
    overviewWindowGone(w);
    dndWindowGone(w);
    if (w->infoSent) {
        luma_header gone{LUMA_INFO_WINDOW_GONE, 0, w->gid};
        broadcastShell(&gone, sizeof(gone));
        w->infoSent = false;
    }
    if (focus == w) {
        focus = nullptr;
        focusBest();
    }
    if (w->parent) sendConfigure(w->parent);
    if (isShellKind(w->kind)) updateWorkArea();
    markApp(w->client);
    orderDirty = infoDirty = true;
    pointerMoved();
    scheduleFrame();
}

void Server::removeWindow(Window* w)
{
    unmapWindow(w, false);
    windowGoneFromInput(w);
    overviewWindowGone(w);
    dndWindowGone(w);
    for (Window* c : w->children) {
        c->parent = nullptr;
        // A popup without the window it hangs on makes no sense.
        if (isPopupKind(c->kind) && c->mapped) {
            c->dismissed = true;
            unmapWindow(c, false);
            sendValue(c->client, LUMA_POPUP_DONE, c->id, 0);
        }
    }
    w->children.clear();
    if (w->parent) {
        auto& sib = w->parent->children;
        sib.erase(std::remove(sib.begin(), sib.end(), w), sib.end());
        Window* parent = w->parent;
        w->parent = nullptr;
        sendConfigure(parent);
    }
    stack.erase(std::remove(stack.begin(), stack.end(), w), stack.end());
    bool reserved = false;
    for (size_t i = 0; i < reserves.size();)
        if (reserves[i].win == w) reserves.erase(reserves.begin() + (long)i), reserved = true;
        else i++;
    if (reserved) updateWorkArea();
    if (w->buffer) {
        if (!w->client->dead) releaseBuffer(w->client, w->buffer);
        else w->buffer->window = nullptr;
        w->buffer = nullptr;
    }
    compositor->windowGone(w);
    if (focus == w) focus = nullptr, focusBest();
    scheduleFrame();
}

void Server::closeRequest(Window* w)
{
    luma_header h{LUMA_CLOSE, 0, w->id};
    send(w->client, &h, sizeof(h));
}

// --- Popups ----------------------------------------------------------------------------
Window* Server::topPopup() const
{
    for (size_t i = stack.size(); i-- > 0;)
        if (stack[i]->kind == LUMA_KIND_POPUP && isShown(stack[i])) return stack[i];
    return nullptr;
}

void Server::dismissPopup(Window* w)
{
    if (!w->mapped || w->dismissed) return;
    for (size_t i = w->children.size(); i-- > 0;)
        if (i < w->children.size() && isPopupKind(w->children[i]->kind)) dismissPopup(w->children[i]);
    if (isShown(w)) makeGhost(w);
    w->dismissed = true;
    unmapWindow(w, false);
    sendValue(w->client, LUMA_POPUP_DONE, w->id, 0);
}

void Server::dismissPopups(Window* keep)
{
    for (size_t i = stack.size(); i-- > 0;) {
        if (i >= stack.size()) continue;
        Window* p = stack[i];
        if (p->kind != LUMA_KIND_POPUP || !p->mapped || p->dismissed) continue;
        bool ancestor = false;
        for (Window* k = keep; k; k = k->parent)
            if (k == p) ancestor = true;
        if (!ancestor) dismissPopup(p);
    }
}

// --- States ----------------------------------------------------------------------------
void Server::setMinimized(Window* w, bool on)
{
    if (!isManaged(w) || ((w->state & LUMA_STATE_MINIMIZED) != 0) == on) return;
    if (on && !(w->flags & LUMA_WF_MINIMIZABLE)) return;
    std::vector<std::pair<Window*, Present>> from;
    for (Window* x : stack)
        if (x->mapped && rootOf(x) == rootOf(w)) from.push_back({x, presentation(x, now())});
    if (on) {
        w->state |= LUMA_STATE_MINIMIZED;
        if (drag.win == w) endDrag(true);
        // Minimised windows wait at the far end of the window switcher.
        stack.erase(std::remove(stack.begin(), stack.end(), w), stack.end());
        stack.insert(stack.begin(), w);
        orderDirty = true;
    } else {
        w->state &= ~LUMA_STATE_MINIMIZED;
    }
    if (settings.minimizeAnimation) {
        for (auto& f : from) {
            if (f.first != w) continue;
            animate(w, f.second, on ? design::kMinimizeMs : design::kRestoreMs,
                    on ? Curve::Standard : Curve::Decelerate);
            if (animating(w, now()) && !settings.reduceMotion) w->animArc = true;
        }
    }
    sendConfigure(w);
    markInfo(w);
    overviewRelayout();
    if (on && focus && rootOf(focus) == w) {
        focus = nullptr;
        sendConfigure(w);
        focusBest();
    }
    pointerMoved();
    scheduleFrame();
}

void Server::setZoomed(Window* w, bool on)
{
    if (!isManaged(w) || !(w->flags & LUMA_WF_ZOOMABLE)) return;
    if (w->state & LUMA_STATE_FULLSCREEN) return;
    if (((w->state & LUMA_STATE_ZOOMED) != 0) == on) return;
    if (on) {
        if (!w->hasRestore) w->restore = w->rect, w->hasRestore = true;
        w->state = (w->state | LUMA_STATE_ZOOMED) & ~LUMA_STATE_SNAPPED;
        w->snap = Snap::None;
        setRect(w, snapRect(w, Snap::Zoom), true);
    } else {
        w->state &= ~LUMA_STATE_ZOOMED;
        Rect r = w->hasRestore ? w->restore : w->rect;
        w->hasRestore = false;
        setRect(w, constrainSize(w, r), true);
        keepReachable(w);
    }
    sendConfigure(w);
    markInfo(w);
    scheduleFrame();
}

void Server::setFullscreen(Window* w, bool on)
{
    if (!isManaged(w) || !(w->flags & LUMA_WF_RESIZABLE)) return;
    if (((w->state & LUMA_STATE_FULLSCREEN) != 0) == on) return;
    if (on) {
        if (!w->hasRestore) w->restore = w->rect, w->hasRestore = true;
        w->state |= LUMA_STATE_FULLSCREEN;
        setRect(w, screen, true);
    } else {
        w->state &= ~LUMA_STATE_FULLSCREEN;
        Rect r;
        if (w->state & LUMA_STATE_ZOOMED) r = snapRect(w, Snap::Zoom);
        else if (w->state & LUMA_STATE_SNAPPED) r = snapRect(w, w->snap);
        else r = constrainSize(w, w->hasRestore ? w->restore : w->rect), w->hasRestore = false;
        setRect(w, r, true);
        keepReachable(w);
    }
    sendConfigure(w);
    markInfo(w);
    orderDirty = infoDirty = true;
    scheduleFrame();
}

void Server::setSnap(Window* w, Snap s)
{
    if (!isManaged(w) || (w->state & LUMA_STATE_FULLSCREEN)) return;
    if (s == Snap::Zoom) {
        if (w->flags & LUMA_WF_ZOOMABLE) setZoomed(w, true);
        return;
    }
    if (s == Snap::None) {
        if (w->state & LUMA_STATE_ZOOMED) return setZoomed(w, false);
        if (!(w->state & LUMA_STATE_SNAPPED)) return;
        w->state &= ~LUMA_STATE_SNAPPED;
        w->snap = Snap::None;
        Rect r = w->hasRestore ? w->restore : w->rect;
        w->hasRestore = false;
        setRect(w, constrainSize(w, r), true);
        keepReachable(w);
    } else {
        if (!(w->flags & LUMA_WF_RESIZABLE)) return;
        if (!w->hasRestore) w->restore = w->rect, w->hasRestore = true;
        w->state = (w->state | LUMA_STATE_SNAPPED) & ~LUMA_STATE_ZOOMED;
        w->snap = s;
        setRect(w, snapRect(w, s), true);
    }
    sendConfigure(w);
    markInfo(w);
    scheduleFrame();
}

// --- Workspaces --------------------------------------------------------------------------
void Server::setWorkspace(uint32_t index, bool withAnimation)
{
    if (index >= workspaceCount) index = workspaceCount - 1;
    if (index == workspace) return;
    std::vector<std::pair<Window*, Present>> from;
    for (Window* w : stack) {
        Window* root = rootOf(w);
        if (!w->mapped || !isManaged(root) || (root->flags & LUMA_WF_ALL_WORKSPACES)) continue;
        if (root->workspace == workspace || root->workspace == index)
            from.push_back({w, presentation(w, now())});
    }
    // A window in the hand comes along.
    Window* carried = drag.mode == Interaction::Move ? rootOf(drag.win) : nullptr;
    workspaceFrom = workspace;
    workspace = index;
    if (carried && carried->workspace != index) {
        carried->workspace = index;
        sendConfigure(carried);
        markInfo(carried);
    }
    for (auto& f : from) {
        if (carried && rootOf(f.first) == carried) continue;
        if (withAnimation && !locked) animate(f.first, f.second, design::kWorkspaceMs, Curve::Standard);
    }
    if (!focus || !isShown(focus)) {
        if (focus) {
            Window* old = focus;
            focus = nullptr;
            sendConfigure(old);
            markInfo(old);
        }
        focusBest();
    }
    overviewRelayout();
    sendWorkspace();
    orderDirty = infoDirty = true;
    pointerMoved();
    scheduleFrame();
}

void Server::moveToWorkspace(Window* w, uint32_t index)
{
    w = rootOf(w);
    if (!isManaged(w)) return;
    if (index >= workspaceCount) index = workspaceCount - 1;
    if (w->workspace == index) return;
    std::vector<std::pair<Window*, Present>> from;
    for (Window* x : stack)
        if (x->mapped && rootOf(x) == w) from.push_back({x, presentation(x, now())});
    w->workspace = index;
    for (auto& f : from) animate(f.first, f.second, design::kWorkspaceMs, Curve::Standard);
    sendConfigure(w);
    markInfo(w);
    if (focus && !isShown(focus)) {
        Window* old = focus;
        focus = nullptr;
        sendConfigure(old);
        focusBest();
    }
    overviewRelayout();
    pointerMoved();
    scheduleFrame();
}

void Server::updateWorkArea()
{
    int left = 0, right = 0, top = 0, bottom = 0;
    for (const Reserve& r : reserves) {
        if (!r.win->mapped) continue;
        if (r.edge == LUMA_EDGE_LEFT) left = std::max(left, r.size);
        if (r.edge == LUMA_EDGE_RIGHT) right = std::max(right, r.size);
        if (r.edge == LUMA_EDGE_TOP) top = std::max(top, r.size);
        if (r.edge == LUMA_EDGE_BOTTOM) bottom = std::max(bottom, r.size);
    }
    // Reservations can never eat the whole screen.
    left = clampv(left, 0, screen.w / 3), right = clampv(right, 0, screen.w / 3);
    top = clampv(top, 0, screen.h / 3), bottom = clampv(bottom, 0, screen.h / 3);
    Rect area(screen.x + left, screen.y + top, screen.w - left - right, screen.h - top - bottom);
    if (area == workArea) return;
    workArea = area;
    screenChanged();
}

// --- Scene ----------------------------------------------------------------------------------
bool Node::sameLook(const Node& o) const
{
    return key == o.key && kind == o.kind && frame == o.frame && natW == o.natW && natH == o.natH &&
           alpha == o.alpha && shadow == o.shadow && flash == o.flash && corners == o.corners &&
           outline == o.outline && flat == o.flat && radius == o.radius && color == o.color &&
           border == o.border && clip == o.clip && img.w == o.img.w && img.h == o.img.h &&
           img.opaque == o.img.opaque;
}

bool Server::sceneAnimating(Nanos t) const
{
    for (const Window* w : stack) {
        if (animating(w, t)) return true;
        if (w->flashStart && t < w->flashStart + 420 * kMs) return true;
    }
    if (!ghosts.empty()) return true;
    if (snapPreviewAt && t < snapPreviewAt + (Nanos)design::kSnapPreviewMs * kMs) return true;
    if (themeFadeStart && t < themeFadeStart + (Nanos)design::kThemeFadeMs * kMs) return true;
    return false;
}

static uint8_t shadowFor(const Server& s, const Window* w, bool tiled)
{
    if ((w->flags & LUMA_WF_NO_SHADOW) || tiled) return design::ShadowNone;
    switch (w->kind) {
    case LUMA_KIND_NORMAL:
    case LUMA_KIND_DIALOG:
    case LUMA_KIND_UTILITY: {
        bool active = s.focus && s.rootOf(s.focus) == s.rootOf(const_cast<Window*>(w));
        return active ? design::ShadowActive : design::ShadowInactive;
    }
    case LUMA_KIND_POPUP:
    case LUMA_KIND_NOTIFICATION: return design::ShadowMenu;
    case LUMA_KIND_TOOLTIP: return design::ShadowTooltip;
    case LUMA_KIND_DOCK: return design::ShadowDock;
    case LUMA_KIND_OVERLAY: return design::ShadowActive;
    default: return design::ShadowNone;
    }
}

void Server::buildScene(std::vector<Node>& out, Nanos t)
{
    out.clear();
    for (size_t i = 0; i < ghosts.size();)
        if (t >= ghosts[i]->start + ghosts[i]->dur || locked) {
            freeSurface(ghosts[i]->image);
            ghosts.erase(ghosts.begin() + (long)i);
        } else {
            i++;
        }

    // Shown windows, and those still on their way out (minimising, sliding to
    // another workspace).  Nothing but the lock screen exists while locked.
    std::vector<std::pair<int, Window*>> list;
    for (Window* w : stack) {
        if (!w->buffer || !w->mapped || w->dismissed) continue;
        if (!isShown(w) && (locked || !animating(w, t))) continue;
        list.push_back({layerOf(w), w});
    }
    std::stable_sort(list.begin(), list.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });

    bool overviewOn = overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP;
    bool overviewBelowDone = false;
    size_t gi = 0;
    std::vector<Ghost*> gs;
    for (auto& g : ghosts) gs.push_back(g.get());
    std::stable_sort(gs.begin(), gs.end(), [](Ghost* a, Ghost* b) { return a->layer < b->layer; });
    auto emitGhosts = [&](int upTo) {
        for (; gi < gs.size() && gs[gi]->layer <= upTo; gi++) {
            Ghost* g = gs[gi];
            float u = (float)ease(g->curve, (double)(t - g->start) / (double)g->dur);
            Node n;
            n.key = g->key;
            n.frame = mix(g->from.r, g->to.r, u).round();
            n.natW = g->image.width;
            n.natH = g->image.height;
            n.alpha = (uint8_t)lroundf(255 * clampv(mixf(g->from.opacity, g->to.opacity, u), 0.0f, 1.0f));
            n.img = Image{g->image.pixels, g->image.width, g->image.height, g->image.stride, false};
            if (n.alpha) out.push_back(n);
        }
    };

    for (size_t i = 0; i < list.size(); i++) {
        int layer = list[i].first;
        Window* w = list[i].second;
        if (overviewOn && !overviewBelowDone && layer >= LNormal) {
            overviewScene(out, t, true);        // veil between desktop and windows
            overviewBelowDone = true;
        }
        emitGhosts(layer - 1);
        Present p = presentation(w, t);
        Node n;
        n.key = n.source = w->gid;
        n.win = w;
        n.img = w->buffer->image();
        n.natW = w->rect.w;
        n.natH = w->rect.h;
        n.frame = p.r.round();
        n.alpha = (uint8_t)lroundf(255 * clampv(p.opacity, 0.0f, 1.0f));
        if (!n.alpha) continue;
        bool scaled = n.frame.w != n.natW || n.frame.h != n.natH;
        bool tiled = w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED);
        n.radius = scaled ? (int)lroundf((float)w->radius * (float)n.frame.w / (float)std::max(1, n.natW))
                          : w->radius;
        if (w->state & LUMA_STATE_FULLSCREEN) {
            n.radius = 0;
        } else if (tiled && !scaled) {
            // Square where the window touches the edge of the screen.
            bool l = w->rect.x <= screen.x, r = w->rect.right() >= screen.right();
            bool tp = w->rect.y <= screen.y, b = w->rect.bottom() >= screen.bottom();
            n.corners = (uint8_t)((l || tp ? 0 : 1) | (r || tp ? 0 : 2) | (l || b ? 0 : 4) | (r || b ? 0 : 8));
        }
        n.shadow = shadowFor(*this, w, tiled && !animating(w, t));
        n.outline = n.shadow != design::ShadowNone;
        bool moving = w->movedAt && t < w->movedAt + 120 * kMs;
        n.flat = settings.quality == 0 || settings.reduceTransparency || settings.highContrast ||
                 moving || scaled || n.alpha < 255 || animating(w, t);
        if (w->flashStart) {
            Nanos age = t - w->flashStart;
            if (age < 420 * kMs) {
                double u = (double)age / (420.0 * kMs);
                double s = sin(u * 2 * M_PI);   // two pulses
                n.flash = (uint8_t)lround(90 * s * s);
            } else {
                w->flashStart = 0;
            }
        }
        // The snap target shows just below the window in the hand.
        if (drag.mode == Interaction::Move && rootOf(drag.win) == w && !snapPreview.empty()) {
            float u = snapPreviewAt ? clampv((float)(t - snapPreviewAt) /
                                             (float)(design::kSnapPreviewMs * kMs), 0.0f, 1.0f) : 1.0f;
            float e = (float)ease(Curve::Decelerate, u);
            Node s;
            s.kind = Node::Solid;
            s.key = kKeySpecial | 1;
            RectF fromR = snapPreviewFrom.empty() ? RectF(snapPreview).scaledAboutCentre(0.96f)
                                                  : RectF(snapPreviewFrom);
            s.frame = mix(fromR, RectF(snapPreview), e).round().inflate(-6);
            s.natW = s.frame.w, s.natH = s.frame.h;
            s.radius = 12;
            uint32_t accent = settings.dark ? design::kAccentDark : design::kAccentLight;
            s.color = (accent & 0xffffff) | 0x38000000;
            s.border = (accent & 0xffffff) | 0xb0000000;
            s.alpha = (uint8_t)lroundf(255 * (snapPreviewFrom.empty() ? e : 1.0f));
            if (s.alpha && !s.frame.empty()) out.push_back(s);
        }
        out.push_back(n);
    }
    if (overviewOn && !overviewBelowDone) overviewScene(out, t, true);
    emitGhosts(1000);
    if (overviewOn) overviewScene(out, t, false);       // workspace strip, highlight

    if (dnd.active && dnd.icon && !dnd.dropped) {
        Node n;
        n.key = kKeySpecial | 2;
        n.img = dnd.icon->image();
        n.natW = dnd.icon->w;
        n.natH = dnd.icon->h;
        n.frame = Rect(px - dnd.hotX, py - dnd.hotY, n.natW, n.natH);
        n.alpha = 216;
        out.push_back(n);
    }
    if (themeFadeStart) {
        Nanos age = t - themeFadeStart;
        if (age < (Nanos)design::kThemeFadeMs * kMs && themeFade.pixels) {
            Node n;
            n.key = kKeySpecial | 3;
            n.img = Image{themeFade.pixels, themeFade.width, themeFade.height, themeFade.stride, true};
            n.natW = themeFade.width;
            n.natH = themeFade.height;
            n.frame = Rect(0, 0, n.natW, n.natH);
            n.alpha = (uint8_t)(255 - 255 * age / ((Nanos)design::kThemeFadeMs * kMs));
            if (n.alpha) out.push_back(n);
        } else {
            themeFadeStart = 0;
            freeSurface(themeFade);
        }
    }
}

void Server::updateVisibility(const std::vector<Node>& scene)
{
    std::vector<bool> vis;
    compositor->visibility(scene, vis);
    std::vector<Window*> seen;
    for (size_t i = 0; i < scene.size(); i++) {
        Window* w = scene[i].win;
        if (!w || scene[i].kind != Node::Content) continue;
        seen.push_back(w);
        if (w->visible != vis[i]) {
            w->visible = vis[i];
            sendConfigure(w);
            markInfo(w);
        }
    }
    for (Window* w : stack)
        if (w->visible && std::find(seen.begin(), seen.end(), w) == seen.end()) {
            w->visible = false;
            sendConfigure(w);
            markInfo(w);
        }
}

void Server::afterFrame(Nanos t)
{
    for (Window* w : stack) {
        if (!w->frameWanted || !w->visible) continue;
        w->frameWanted = false;
        luma_frame m{};
        m.time_ns = t;
        sendMsg(w->client, m, LUMA_FRAME, w->id);
    }
}

}  // namespace ws
