// Overview ("Mission Control"): every window of the workspace side by side,
// the workspaces as a strip of small pictures above them.
#include <algorithm>

#include <minios/input.h>

#include "compositor.h"
#include "server.h"

namespace ws {

namespace {
constexpr int kStripThumbW = 168, kStripGap = 16, kStripTop = 14;
constexpr uint64_t kKeyVeil = kKeySpecial | 16, kKeyRing = kKeySpecial | 17;
constexpr uint64_t kKeySpace = kKeySpecial | 0x100, kKeyMini = 16ull << 32;
}  // namespace

bool Server::overviewVisible(Nanos t) const
{
    if (!overview) return false;
    if (overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP) return true;
    return overview->hiddenAt && t < overview->hiddenAt + (Nanos)design::kOverviewMs * kMs;
}

void Server::overviewLayout()
{
    if (!overview) overview = std::make_unique<Overview>();
    Overview& o = *overview;
    o.slots.clear();
    o.spaces.clear();

    int thumbH = kStripThumbW * screen.h / std::max(1, screen.w);
    int count = (int)workspaceCount;
    int stripW = count * kStripThumbW + (count - 1) * kStripGap;
    int sx = workArea.x + (workArea.w - stripW) / 2, sy = workArea.y + kStripTop;
    for (int i = 0; i < count; i++)
        o.spaces.push_back(Rect(sx + i * (kStripThumbW + kStripGap), sy, kStripThumbW, thumbH));

    std::vector<Window*> wins;
    for (Window* w : stack) {
        if (!w->mapped || !w->buffer || w->parent || !isManaged(w)) continue;
        if (w->state & LUMA_STATE_MINIMIZED) continue;
        if (w->workspace != workspace && !(w->flags & LUMA_WF_ALL_WORKSPACES)) continue;
        if (overviewMode == LUMA_OVERVIEW_APP && w->client != activeClient) continue;
        wins.push_back(w);
    }
    // Creation order: the arrangement does not change when focus does.
    std::sort(wins.begin(), wins.end(), [](Window* a, Window* b) { return a->gid < b->gid; });
    if (wins.empty()) return;

    const int pad = 36, gap = 28;
    Rect area(workArea.x + pad, sy + thumbH + pad, workArea.w - 2 * pad,
              workArea.bottom() - (sy + thumbH + pad) - pad);
    if (area.w < 64 || area.h < 64) area = workArea.inflate(-8);
    int n = (int)wins.size(), bestCols = 1;
    double bestScale = 0;
    for (int cols = 1; cols <= n; cols++) {
        int rows = (n + cols - 1) / cols;
        double cw = (double)(area.w - gap * (cols - 1)) / cols, ch = (double)(area.h - gap * (rows - 1)) / rows;
        if (cw < 16 || ch < 16) continue;
        double s = 1.0;
        for (Window* w : wins)
            s = std::min(s, std::min(cw / std::max(1, w->rect.w), ch / std::max(1, w->rect.h)));
        if (s > bestScale + 1e-9) bestScale = s, bestCols = cols;
    }
    int cols = bestCols, rows = (n + cols - 1) / cols;
    double cw = (double)(area.w - gap * (cols - 1)) / cols, ch = (double)(area.h - gap * (rows - 1)) / rows;
    for (int i = 0; i < n; i++) {
        Window* w = wins[(size_t)i];
        int row = i / cols, col = i % cols;
        int inRow = row == rows - 1 ? n - row * cols : cols;    // centre a short last row
        double rowW = inRow * cw + (inRow - 1) * gap;
        double x0 = area.x + (area.w - rowW) / 2 + col * (cw + gap), y0 = area.y + row * (ch + gap);
        double s = std::min(1.0, std::min(cw / std::max(1, w->rect.w), ch / std::max(1, w->rect.h)));
        int tw = std::max(1, (int)lround(w->rect.w * s)), th = std::max(1, (int)lround(w->rect.h * s));
        o.slots.push_back({w, Rect((int)lround(x0 + (cw - tw) / 2), (int)lround(y0 + (ch - th) / 2), tw, th)});
    }
}

void Server::setOverview(uint32_t mode)
{
    if (mode == overviewMode) return;
    if (locked && mode != LUMA_OVERVIEW_OFF) return;
    // Remember where every window is drawn now, change the mode, then let each
    // one glide to its new place.
    std::vector<std::pair<Window*, Present>> from;
    for (Window* w : stack)
        if (w->mapped && w->buffer && isManaged(rootOf(w))) from.push_back({w, presentation(w, now())});
    if (drag.mode != Interaction::None) endDrag(true);
    dismissPopups(nullptr);
    switcherEnd(false);
    if (!overview) overview = std::make_unique<Overview>();
    bool wasGrid = overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP;
    overviewMode = mode;
    showDesktop = mode == LUMA_OVERVIEW_DESKTOP;
    bool grid = mode == LUMA_OVERVIEW_ALL || mode == LUMA_OVERVIEW_APP;
    Overview& o = *overview;
    o.hover = o.pressed = nullptr;
    o.hoverSpace = o.pressedSpace = -1;
    o.dragging = false;
    if (grid) {
        if (!wasGrid) o.shownAt = now();
        o.hiddenAt = 0;
        overviewLayout();
        if (hover) sendPointer(hover, LUMA_POINTER_LEAVE, 0, 0, 0);
        hover = grab = nullptr;
    } else {
        if (wasGrid) o.hiddenAt = now();
        o.slots.clear();
    }
    for (auto& f : from) animate(f.first, f.second, design::kOverviewMs, Curve::Standard);
    if (showDesktop && focus && isManaged(rootOf(focus))) {
        Window* old = focus;
        focus = nullptr;
        sendConfigure(old);
        markInfo(old);
        focusBest();
    } else if (!showDesktop && (!focus || !isShown(focus))) {
        focusBest();
    }
    pointerMoved();
    scheduleFrame();
}

Present Server::overviewTarget(const Window* w, bool* has) const
{
    *has = false;
    Present p;
    if (!overview || (overviewMode != LUMA_OVERVIEW_ALL && overviewMode != LUMA_OVERVIEW_APP)) return p;
    if (!isManaged(rootOf(const_cast<Window*>(w)))) return p;
    *has = true;
    const Overview& o = *overview;
    for (const Overview::Slot& s : o.slots) {
        if (s.win != w) continue;
        p.r = RectF(s.rect);
        if (o.dragging && o.pressed == w) {     // in the hand: smaller, under the pointer
            RectF sm = RectF(s.rect).scaledAboutCentre(0.6f);
            p.r = RectF((float)px - sm.w / 2, (float)py - sm.h / 2, sm.w, sm.h);
            p.opacity = 0.85f;
        }
        return p;
    }
    // Dialogs, utility windows and (in the application mode) foreign windows step aside.
    p.r = RectF(w->rect);
    p.opacity = 0;
    return p;
}

void Server::overviewRelayout()
{
    if (!overview || (overviewMode != LUMA_OVERVIEW_ALL && overviewMode != LUMA_OVERVIEW_APP)) return;
    Overview& o = *overview;
    std::vector<std::pair<Window*, Present>> from;
    for (Window* w : stack)
        if (w->mapped && w->buffer && isManaged(rootOf(w))) from.push_back({w, presentation(w, now())});
    Window* hoverWas = o.hover;
    overviewLayout();
    o.hover = nullptr;
    for (const Overview::Slot& s : o.slots)
        if (s.win == hoverWas) o.hover = hoverWas;
    for (auto& f : from) animate(f.first, f.second, design::kOverviewMs, Curve::Standard);
    scheduleFrame();
}

void Server::overviewWindowGone(Window* w)
{
    if (!overview) return;
    Overview& o = *overview;
    if (o.hover == w) o.hover = nullptr;
    if (o.pressed == w) o.pressed = nullptr, o.dragging = false;
    size_t before = o.slots.size();
    o.slots.erase(std::remove_if(o.slots.begin(), o.slots.end(),
                                 [w](const Overview::Slot& s) { return s.win == w; }), o.slots.end());
    if (o.slots.size() != before) overviewRelayout();   // the others close the gap
}

void Server::overviewScene(std::vector<Node>& out, Nanos t, bool below)
{
    if (!overview) return;
    Overview& o = *overview;
    bool on = overviewMode == LUMA_OVERVIEW_ALL || overviewMode == LUMA_OVERVIEW_APP;
    float dur = (float)std::max(1, motionMs(design::kOverviewMs)) * (float)kMs;
    float k = on ? clampv((float)(t - o.shownAt) / dur, 0.0f, 1.0f)
                 : 1 - clampv((float)(t - o.hiddenAt) / dur, 0.0f, 1.0f);
    k = (float)ease(Curve::Standard, k);
    if (k <= 0) return;
    uint32_t accent = settings.dark ? design::kAccentDark : design::kAccentLight;
    if (below) {
        Node veil;                      // the desktop steps back
        veil.kind = Node::Solid;
        veil.key = kKeyVeil;
        veil.frame = screen;
        veil.natW = screen.w, veil.natH = screen.h;
        veil.color = 0x70000000u;
        veil.alpha = (uint8_t)lroundf(255 * k);
        out.push_back(veil);
        return;
    }
    // Workspace strip.
    Window* desktop = nullptr;
    for (Window* w : stack)
        if (w->kind == LUMA_KIND_DESKTOP && w->mapped && w->buffer) desktop = w;
    for (size_t i = 0; i < o.spaces.size(); i++) {
        const Rect& r = o.spaces[i];
        bool current = i == workspace, hot = (int)i == o.hoverSpace;
        Node bg;
        bg.kind = Node::Solid;
        bg.key = kKeySpace + i;
        bg.frame = r.inflate(3);
        bg.natW = bg.frame.w, bg.natH = bg.frame.h;
        bg.radius = 9;
        bg.color = current || hot ? ((accent & 0xffffff) | (hot && !current ? 0xa0000000u : 0xff000000u))
                                  : 0x66000000u;
        bg.alpha = (uint8_t)lroundf(255 * k);
        out.push_back(bg);
        auto mini = [&](Window* w, const Rect& frame) {
            Node n;
            n.key = kKeyMini | (uint64_t)i << 40 | w->gid;
            n.source = w->gid;
            n.img = w->buffer->image();
            n.natW = w->rect.w;
            n.natH = w->rect.h;
            n.frame = frame;
            n.clip = r;
            n.alpha = (uint8_t)lroundf(255 * k);
            n.radius = w == desktop ? 6 : 2;
            if (!n.frame.empty() && n.alpha) out.push_back(n);
        };
        if (desktop) mini(desktop, r);
        double sx = (double)r.w / std::max(1, screen.w), sy = (double)r.h / std::max(1, screen.h);
        for (Window* w : stack) {
            if (!w->mapped || !w->buffer || !isManaged(w) || (w->state & LUMA_STATE_MINIMIZED)) continue;
            if (w->workspace != i && !(w->flags & LUMA_WF_ALL_WORKSPACES)) continue;
            if (o.dragging && o.pressed == w) continue;
            mini(w, Rect(r.x + (int)lround((w->rect.x - screen.x) * sx), r.y + (int)lround((w->rect.y - screen.y) * sy),
                         std::max(1, (int)lround(w->rect.w * sx)), std::max(1, (int)lround(w->rect.h * sy))));
        }
    }
    // Ring around the window under the pointer.
    if (on && o.hover && !o.dragging) {
        for (const Overview::Slot& s : o.slots) {
            if (s.win != o.hover) continue;
            Node ring;
            ring.kind = Node::Solid;
            ring.key = kKeyRing;
            ring.frame = presentation(s.win, t).r.round().inflate(5);
            ring.natW = ring.frame.w, ring.natH = ring.frame.h;
            ring.radius = 10;
            ring.color = 0;
            ring.border = (accent & 0xffffff) | 0xff000000u;
            ring.alpha = (uint8_t)lroundf(255 * k);
            out.push_back(ring);
            Node ring2 = ring;          // two pixels wide
            ring2.key = kKeyRing + 1;
            ring2.frame = ring.frame.inflate(-1);
            ring2.natW = ring2.frame.w, ring2.natH = ring2.frame.h;
            ring2.radius = 9;
            out.push_back(ring2);
        }
    }
}

bool Server::overviewPointer(uint32_t kind, uint32_t button)
{
    if (!overview || (overviewMode != LUMA_OVERVIEW_ALL && overviewMode != LUMA_OVERVIEW_APP)) return false;
    Overview& o = *overview;
    Window* over = nullptr;
    int space = -1;
    for (size_t i = 0; i < o.spaces.size(); i++)
        if (o.spaces[i].inflate(4).contains(px, py)) space = (int)i;
    if (space < 0)
        for (const Overview::Slot& s : o.slots)
            if (s.rect.contains(px, py)) over = s.win;

    if (kind == LUMA_POINTER_MOVE) {
        if (o.pressed && !o.dragging && (abs(px - o.pressX) > 6 || abs(py - o.pressY) > 6)) {
            o.dragging = true;
            Present from = presentation(o.pressed, now());
            animate(o.pressed, from, 120, Curve::Decelerate);
        }
        if (o.hover != over || o.hoverSpace != space || o.dragging) {
            o.hover = over;
            o.hoverSpace = space;
            scheduleFrame();
        }
        return true;
    }
    if (button != 1) return true;
    if (kind == LUMA_POINTER_DOWN) {
        o.pressed = over;
        o.pressedSpace = space;
        o.pressedNothing = !over && space < 0;
        o.pressX = px;
        o.pressY = py;
        o.dragging = false;
        return true;
    }
    // Release.
    Window* pressed = o.pressed;
    bool dragging = o.dragging;
    int pressedSpace = o.pressedSpace;
    bool nothing = o.pressedNothing;
    o.pressed = nullptr;
    o.pressedSpace = -1;
    o.pressedNothing = false;
    if (pressed && dragging) {
        Present from = presentation(pressed, now());
        o.dragging = false;
        if (space >= 0 && (uint32_t)space != pressed->workspace &&
            !(pressed->flags & LUMA_WF_ALL_WORKSPACES)) {
            moveToWorkspace(pressed, (uint32_t)space);  // lays the others out again
        } else {
            animate(pressed, from, design::kGeometryMs, Curve::Standard);
        }
        scheduleFrame();
    } else if (pressed && over == pressed) {
        activate(pressed);              // leaves the overview
    } else if (pressedSpace >= 0 && space == pressedSpace) {
        setOverview(LUMA_OVERVIEW_OFF);
        setWorkspace((uint32_t)space);
    } else if (nothing && !over && space < 0) {
        setOverview(LUMA_OVERVIEW_OFF);
    }
    return true;
}

bool Server::overviewKey(uint32_t code, bool down)
{
    if (!overview || (overviewMode != LUMA_OVERVIEW_ALL && overviewMode != LUMA_OVERVIEW_APP)) {
        // Show desktop ends with Escape too.
        if (overviewMode == LUMA_OVERVIEW_DESKTOP && down && code == KEY_ESC) {
            setOverview(LUMA_OVERVIEW_OFF);
            return true;
        }
        return false;
    }
    Overview& o = *overview;
    bool modifier = code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT || code == KEY_LEFTCTRL ||
                    code == KEY_RIGHTCTRL || code == KEY_LEFTALT || code == KEY_RIGHTALT ||
                    code == KEY_LEFTMETA || code == KEY_RIGHTMETA;
    if (modifier) return false;
    // Workspace and overview shortcuts keep working; everything else is ours.
    uint32_t m = mods & (LUMA_MOD_SHIFT | LUMA_MOD_CTRL | LUMA_MOD_ALT | LUMA_MOD_SUPER);
    if (m) return false;
    if (!down) return true;
    if (code == KEY_ESC) {
        setOverview(LUMA_OVERVIEW_OFF);
    } else if ((code == KEY_ENTER || code == KEY_KPENTER || code == KEY_SPACE) && o.hover) {
        activate(o.hover);
    } else if ((code == KEY_LEFT || code == KEY_RIGHT || code == KEY_TAB) && !o.slots.empty()) {
        size_t n = o.slots.size(), at = n;
        for (size_t i = 0; i < n; i++)
            if (o.slots[i].win == o.hover) at = i;
        at = at == n ? 0 : (at + (code == KEY_LEFT ? n - 1 : 1)) % n;
        o.hover = o.slots[at].win;
        scheduleFrame();
    }
    return true;
}

}  // namespace ws
