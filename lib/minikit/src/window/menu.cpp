// Pop-up menus: every open menu is a small popup window; one tracker handles
// the pointer and the keyboard for all of them.
#include <minikit/minikit.h>

#include <cmath>

#include "../core/theme.h"
#include "private.h"

namespace mk {

MenuItem::MenuItem(std::string title, std::function<void()> action, Shortcut shortcut, Icon icon)
    : title(std::move(title)), action(std::move(action)), shortcut(shortcut), icon(std::move(icon)) {}
MenuItem::MenuItem(std::string title, std::vector<MenuItem> submenu)
    : title(std::move(title)), submenu(std::move(submenu)) {}

namespace {

// Metrics of docs/DESIGN.md, "Menu row".
constexpr float menuPadding = 5, rowPadding = 10, separatorHeight = 11, iconSize = 16, iconGap = 9;
constexpr float shortcutGap = 28, arrowZone = 20, maxWidth = 420;
constexpr int blinkMs = 60, submenuDelay = 160, triangleMs = 300, typeMs = 900;

Font smallFont() { return theme().body.sized(12 * theme().textScale); }
float rowHeight() { return std::floor(26 * std::max(1.0f, theme().textScale) + 0.5f); }

class MenuPanel : public View {
public:
    MenuPanel(std::vector<MenuItem> list, float minimum) : items(std::move(list)), minWidth(minimum)
    {
        // Titles of a group line up: they are indented when one row has a symbol.
        indents.resize(items.size());
        for (size_t start = 0; start < items.size();) {
            size_t end = start;
            float indent = 0;
            for (; end < items.size() && !items[end].separator; end++)
                indent = std::max(indent, items[end].icon ? iconSize + iconGap : items[end].checked ? 17.0f : 0);
            for (size_t i = start; i < end; i++) indents[i] = indent;
            start = end + 1;
        }
        clips = true;
    }
    std::vector<MenuItem> items;
    std::vector<float> indents;
    float minWidth;
    int hot = -1;
    bool blink = false;
    float offset = 0;                               // scrolled

    float contentHeight() const
    {
        float h = 0;
        for (const MenuItem& i : items) h += i.separator ? separatorHeight : rowHeight();
        return h;
    }
    Size measure(Size available) override
    {
        const Theme& t = theme();
        float width = 0;
        for (size_t i = 0; i < items.size(); i++) {
            const MenuItem& item = items[i];
            if (item.separator) continue;
            float w = 2 * rowPadding + indents[i] + t.body.width(item.title);
            if (!item.submenu.empty()) w += shortcutGap + 12;
            else if (item.shortcut) w += shortcutGap + smallFont().width(item.shortcut.display());
            width = std::max(width, w);
        }
        width = std::min(std::max(std::ceil(width), 120.0f), maxWidth);
        return {std::max(width + 2 * menuPadding, minWidth), std::min(contentHeight() + 2 * menuPadding, available.h)};
    }
    bool scrolls() const { return contentHeight() + 2 * menuPadding > bounds().h + 0.5f; }
    float maxOffset() const { return std::max(0.0f, contentHeight() + 2 * menuPadding - bounds().h); }
    bool arrowUp() const { return scrolls() && offset > 0; }
    bool arrowDown() const { return scrolls() && offset < maxOffset() - 0.5f; }

    Rect rowRect(int index) const
    {
        float y = menuPadding - offset;
        for (int i = 0; i < index; i++) y += items[static_cast<size_t>(i)].separator ? separatorHeight : rowHeight();
        return {menuPadding, y, bounds().w - 2 * menuPadding,
                items[static_cast<size_t>(index)].separator ? separatorHeight : rowHeight()};
    }
    int rowAt(Point p) const
    {
        if (!bounds().contains(p)) return -1;
        if ((arrowUp() && p.y < arrowZone) || (arrowDown() && p.y >= bounds().h - arrowZone)) return -1;
        float y = menuPadding - offset;
        for (size_t i = 0; i < items.size(); i++) {
            float h = items[i].separator ? separatorHeight : rowHeight();
            if (p.y >= y && p.y < y + h) return items[i].separator ? -1 : static_cast<int>(i);
            y += h;
        }
        return -1;
    }
    bool selectable(int i) const
    {
        return i >= 0 && i < static_cast<int>(items.size()) && !items[static_cast<size_t>(i)].separator &&
               items[static_cast<size_t>(i)].enabled;
    }
    void setHot(int i)
    {
        if (i == hot) return;
        if (hot >= 0) invalidate(rowRect(hot));
        hot = i;
        if (hot < 0) return;
        // Bring it into view after keyboard movement.
        Rect r = rowRect(hot);
        float top = arrowUp() ? arrowZone : menuPadding, bottom = bounds().h - (arrowDown() ? arrowZone : menuPadding);
        if (scrolls() && r.y < top) scrollBy(r.y - top);
        else if (scrolls() && r.bottom() > bottom) scrollBy(r.bottom() - bottom);
        invalidate(rowRect(hot));
    }
    bool scrollBy(float d)
    {
        float to = std::clamp(offset + d, 0.0f, maxOffset());
        if (to == offset) return false;
        offset = to;
        invalidate();
        return true;
    }

    void paint(Painter& p) override
    {
        const Theme& t = theme();
        for (size_t i = 0; i < items.size(); i++) {
            const MenuItem& item = items[i];
            Rect r = rowRect(static_cast<int>(i));
            if (!p.visible(r)) continue;
            if (item.separator) {
                p.hline(r.x + rowPadding, r.y + 5, r.w - 2 * rowPadding, t.separator);
                continue;
            }
            bool on = static_cast<int>(i) == hot && item.enabled && !blink;
            if (on) p.fill(r, 6, t.accent);
            Color main = !item.enabled ? t.textDisabled : on ? t.onAccent : t.text;
            Color second = !item.enabled ? t.textDisabled : on ? gfx_with_alpha(t.onAccent, 0.8f) : t.textTertiary;
            float x = r.x + rowPadding;
            if (item.checked) p.icon("symbols/check", {x - 1, r.y + (r.h - 14) / 2, 14, 14}, main);
            else if (item.icon) p.icon(item.icon, {x, r.y + (r.h - iconSize) / 2, iconSize, iconSize}, main);
            x += indents[i];
            float right = r.right() - rowPadding;
            if (!item.submenu.empty()) {
                p.icon("symbols/chevron-right", {right - 11, r.y + (r.h - 12) / 2, 12, 12}, second);
                right -= 12 + 8;
            } else if (item.shortcut) {
                std::string keys = item.shortcut.display();
                float w = smallFont().width(keys);
                p.text(keys, {right - w, r.y, w + 1, r.h}, smallFont(), second);
                right -= w + 12;
            }
            p.text(item.title, {x, r.y, right - x, r.h}, t.body, main);
        }
    }
    void paintOver(Painter& p) override
    {
        const Theme& t = theme();
        auto arrow = [&](Rect zone, const char* icon) {
            p.fill(zone, t.menu);
            p.icon(icon, zone.centered({12, 12}), t.textSecondary);
        };
        if (arrowUp()) arrow({0, 0, bounds().w, arrowZone}, "symbols/chevron-up");
        if (arrowDown()) arrow({0, bounds().h - arrowZone, bounds().w, arrowZone}, "symbols/chevron-down");
    }
    const char* role() const override { return "menu"; }
    std::vector<Part> accessibleParts() const override
    {
        std::vector<Part> parts;
        for (size_t i = 0; i < items.size(); i++)
            if (!items[i].separator)
                parts.push_back({"menuitem", items[i].title, rowRect(static_cast<int>(i)), items[i].checked, items[i].enabled});
        return parts;
    }
};

struct Level {
    uint32_t window;                                // looked up by id: it may be gone
    MenuPanel* panel;
    int openRow = -1;                               // whose submenu is the next level
};

struct Tracker {
    std::vector<Level> levels;
    std::function<void()> closed;
    bool pressedInside = false, moved = false, choosing = false;
    Point opened;                                   // pointer when the menu opened
    bool haveOpened = false;
    uint64_t openedAt = 0;
    Point last;                                     // previous pointer position, screen
    int submenuTimer = 0, scrollTimer = 0, triangleTimer = 0;
    std::string typed;
    uint64_t typedAt = 0;
    int generation = 0;                             // of the open menu
    uint32_t owner = 0;                             // window it was opened from
};
Tracker& tracker()
{
    static Tracker* t = new Tracker;
    return *t;
}

void stop(int& timer)
{
    if (timer) EventLoop::get().stopTimer(timer);
    timer = 0;
}
Rect screenRectOf(const Level& l)
{
    Window::Private* w = findWindow(l.window);
    if (!w) return {};
    return {static_cast<float>(w->screenRect.x) / layoutScale, static_cast<float>(w->screenRect.y) / layoutScale,
            w->size.w, w->size.h};
}

void closeFrom(size_t level)
{
    Tracker& t = tracker();
    stop(t.submenuTimer);
    stop(t.triangleTimer);
    while (t.levels.size() > level) {
        uint32_t id = t.levels.back().window;
        t.levels.pop_back();
        if (Window::Private* w = findWindow(id)) {
            w->dismissed = nullptr;
            w->window->destroy();
        }
    }
    if (level > 0 && level <= t.levels.size()) t.levels[level - 1].openRow = -1;
    if (level == 0) {
        stop(t.scrollTimer);
        t.choosing = false;
        std::function<void()> closed = std::move(t.closed);
        t.closed = nullptr;
        if (closed) closed();
    }
}

void openLevel(Window* parent, Rect anchor, luma_side side, std::vector<MenuItem> items, float minWidth)
{
    Tracker& t = tracker();
    menus::refresh(items);
    auto panel = std::make_unique<MenuPanel>(std::move(items), minWidth);
    MenuPanel* raw = panel.get();
    // As high as the screen allows; the rest scrolls.
    Size n = raw->measured({1e6f, std::max(120.0f, screenSizeLogical().h - 40)});
    int generation = t.generation;
    size_t level = t.levels.size();
    Window* w = openPopup(parent, anchor, side, n, LUMA_KIND_POPUP, LUMA_WF_GRAB, theme().menuRadius,
                          std::move(panel), [generation, level] {
                              // Dismissed by the server.
                              Tracker& now = tracker();
                              if (now.generation == generation && now.levels.size() > level) closeFrom(0);
                          });
    t.levels.push_back({w->d->id, raw});
}

void openSubmenu(size_t level, int row, bool selectFirst)
{
    Tracker& t = tracker();
    if (level >= t.levels.size()) return;
    MenuPanel* panel = t.levels[level].panel;
    if (!panel->selectable(row) || panel->items[static_cast<size_t>(row)].submenu.empty()) return;
    if (t.levels[level].openRow != row) {
        closeFrom(level + 1);
        Window::Private* w = findWindow(t.levels[level].window);
        if (!w) return;
        t.levels[level].openRow = row;
        // The first rows of both menus are on one line.
        Rect r = panel->rowRect(row);
        r = {0, r.y - menuPadding, panel->bounds().w, r.h + menuPadding};
        openLevel(w->window, r, LUMA_RIGHT, panel->items[static_cast<size_t>(row)].submenu, 0);
    }
    if (selectFirst && t.levels.size() > level + 1) {
        MenuPanel* sub = t.levels[level + 1].panel;
        for (int i = 0; i < static_cast<int>(sub->items.size()); i++)
            if (sub->selectable(i)) {
                sub->setHot(i);
                break;
            }
    }
}

void choose(size_t level, int row)
{
    Tracker& t = tracker();
    MenuPanel* panel = t.levels[level].panel;
    if (!panel->selectable(row) || t.choosing) return;
    if (!panel->items[static_cast<size_t>(row)].submenu.empty()) {
        openSubmenu(level, row, false);
        return;
    }
    std::function<void()> action = panel->items[static_cast<size_t>(row)].action;
    auto finish = [action, generation = t.generation] {
        if (tracker().generation != generation || tracker().levels.empty()) return;
        closeFrom(0);
        if (action) action();
    };
    panel->setHot(row);
    if (theme().reduceMotion) {
        t.choosing = true;
        EventLoop::get().startTimer(0, false, finish);
        return;
    }
    t.choosing = true;
    panel->blink = true;
    panel->invalidate();
    EventLoop::get().startTimer(blinkMs, false, finish);
}

// Is p inside the triangle a, b, c?
bool inTriangle(Point p, Point a, Point b, Point c)
{
    auto side = [](Point p, Point q, Point r) { return (p.x - r.x) * (q.y - r.y) - (q.x - r.x) * (p.y - r.y); };
    float d1 = side(p, a, b), d2 = side(p, b, c), d3 = side(p, c, a);
    bool negative = d1 < 0 || d2 < 0 || d3 < 0, positive = d1 > 0 || d2 > 0 || d3 > 0;
    return !(negative && positive);
}

void hover(size_t level, int row)
{
    Tracker& t = tracker();
    if (level >= t.levels.size()) return;
    MenuPanel* panel = t.levels[level].panel;
    if (t.levels[level].openRow >= 0 && row != t.levels[level].openRow) closeFrom(level + 1);
    // Deeper levels lose their mark while the pointer is on their parent.
    for (size_t i = level + 1; i < t.levels.size(); i++) t.levels[i].panel->setHot(-1);
    if (panel->hot == row) return;
    stop(t.submenuTimer);
    panel->setHot(row);
    if (panel->selectable(row) && !panel->items[static_cast<size_t>(row)].submenu.empty() &&
        t.levels[level].openRow != row)
        t.submenuTimer = EventLoop::get().startTimer(submenuDelay, false, [level, row, generation = t.generation] {
            Tracker& now = tracker();
            now.submenuTimer = 0;
            if (now.generation == generation && level < now.levels.size() && now.levels[level].panel->hot == row)
                openSubmenu(level, row, false);
        });
}

int levelAt(Point screen)
{
    Tracker& t = tracker();
    for (size_t i = t.levels.size(); i-- > 0;)
        if (screenRectOf(t.levels[i]).contains(screen)) return static_cast<int>(i);
    return -1;
}

void autoScroll(size_t level, Point local)
{
    Tracker& t = tracker();
    MenuPanel* panel = t.levels[level].panel;
    int direction = panel->arrowUp() && local.y < arrowZone ? -1
                  : panel->arrowDown() && local.y >= panel->bounds().h - arrowZone ? 1 : 0;
    if (!direction) {
        stop(t.scrollTimer);
        return;
    }
    if (t.scrollTimer) return;
    hover(level, -1);
    t.scrollTimer = EventLoop::get().startTimer(40, true, [level, direction, generation = t.generation] {
        Tracker& now = tracker();
        if (now.generation != generation || level >= now.levels.size() ||
            !now.levels[level].panel->scrollBy(static_cast<float>(direction) * rowHeight() / 2))
            stop(now.scrollTimer);
    });
}

void pointerAt(Point screen)
{
    Tracker& t = tracker();
    int level = levelAt(screen);
    Point before = t.last;
    t.last = screen;
    if (level < 0) {
        stop(t.scrollTimer);
        size_t top = t.levels.size() - 1;
        if (t.levels[top].openRow < 0) t.levels[top].panel->setHot(-1);
        return;
    }
    size_t l = static_cast<size_t>(level);
    Rect r = screenRectOf(t.levels[l]);
    Point local = {screen.x - r.x, screen.y - r.y};
    autoScroll(l, local);
    int row = t.levels[l].panel->rowAt(local);
    if (t.levels[l].openRow >= 0 && row != t.levels[l].openRow && l + 1 < t.levels.size()) {
        // On the way to the open submenu the pointer crosses other rows.
        Rect sub = screenRectOf(t.levels[l + 1]);
        bool rightward = sub.x >= r.x + r.w / 2;
        float x = rightward ? sub.x : sub.right();
        bool towards = rightward ? screen.x > before.x : screen.x < before.x;
        if (towards && inTriangle(screen, before, {x, sub.y - 8}, {x, sub.bottom() + 8})) {
            stop(t.triangleTimer);
            t.triangleTimer = EventLoop::get().startTimer(triangleMs, false, [l, generation = t.generation] {
                Tracker& now = tracker();
                now.triangleTimer = 0;
                if (now.generation != generation || l >= now.levels.size() || levelAt(now.last) != static_cast<int>(l)) return;
                Rect at = screenRectOf(now.levels[l]);
                hover(l, now.levels[l].panel->rowAt({now.last.x - at.x, now.last.y - at.y}));
            });
            return;
        }
    }
    stop(t.triangleTimer);
    hover(l, row);
}

void moveHot(int direction)
{
    Tracker& t = tracker();
    MenuPanel* panel = t.levels.back().panel;
    int n = static_cast<int>(panel->items.size());
    int at = panel->hot < 0 ? (direction > 0 ? -1 : n) : panel->hot;
    for (int i = 0; i < n; i++) {
        at = (at + direction + n) % n;
        if (panel->selectable(at)) {
            panel->setHot(at);
            return;
        }
    }
}

void typeTo(const std::string& text)
{
    Tracker& t = tracker();
    uint64_t now = EventLoop::get().now();
    if (now - t.typedAt > typeMs) t.typed.clear();
    t.typedAt = now;
    t.typed += base::lower(text);
    MenuPanel* panel = t.levels.back().panel;
    int n = static_cast<int>(panel->items.size());
    // One repeated letter steps through the matches; more letters refine.
    bool single = t.typed.size() == base::lower(text).size();
    int start = panel->hot + (single ? 1 : 0);
    if (start < 0) start = 0;
    for (int i = 0; i < n; i++) {
        int k = (start + i) % n;
        if (panel->selectable(k) && base::startsWith(base::lower(panel->items[static_cast<size_t>(k)].title), t.typed)) {
            panel->setHot(k);
            return;
        }
    }
}

}  // namespace

// --- For the rest of the library ------------------------------------------------------------
namespace menus {

bool active() { return !tracker().levels.empty(); }
void closeAll() { if (active()) closeFrom(0); }

void windowGone(Window::Private* w)
{
    Tracker& t = tracker();
    if (active() && w->id == t.owner) {
        t.closed = nullptr;                         // its views are being destroyed
        closeFrom(0);
        return;
    }
    for (size_t i = 0; i < t.levels.size(); i++)
        if (t.levels[i].window == w->id) {
            // Its panel dies with it.
            t.levels.erase(t.levels.begin() + static_cast<ptrdiff_t>(i));
            closeFrom(0);
            return;
        }
}

void refresh(std::vector<MenuItem>& items)
{
    for (MenuItem& i : items) {
        if (i.isEnabled) i.enabled = i.isEnabled();
        if (i.isChecked) i.checked = i.isChecked();
        if (!i.submenu.empty()) refresh(i.submenu);
    }
}
MenuItem* findShortcut(std::vector<MenuItem>& items, const KeyEvent& e)
{
    for (MenuItem& i : items) {
        if (!i.submenu.empty()) {
            if (MenuItem* found = findShortcut(i.submenu, e)) return found;
        } else if (i.shortcut && i.action && i.shortcut.matches(e)) {
            if (i.isEnabled) i.enabled = i.isEnabled();
            if (i.enabled) return &i;
        }
    }
    return nullptr;
}

bool pointer(Window::Private*, const luma_pointer& e)
{
    Tracker& t = tracker();
    EventLoop::Scope scope;
    if (t.choosing) return true;
    Point screen = {static_cast<float>(e.screen_x) / layoutScale, static_cast<float>(e.screen_y) / layoutScale};
    if (!t.haveOpened) t.opened = t.last = screen, t.haveOpened = true;
    if (std::fabs(screen.x - t.opened.x) + std::fabs(screen.y - t.opened.y) > 4) t.moved = true;
    switch (e.kind) {
    case LUMA_POINTER_ENTER:
    case LUMA_POINTER_MOVE:
        if (t.moved) pointerAt(screen);
        return true;
    case LUMA_POINTER_DOWN:
        if (levelAt(screen) < 0) {
            closeFrom(0);
            return true;                    // the click only closes the menu
        }
        t.pressedInside = t.moved = true;
        pointerAt(screen);
        return true;
    case LUMA_POINTER_UP: {
        // A quick click leaves the menu open; press, drag, release chooses.
        bool held = t.moved && EventLoop::get().now() - t.openedAt > 200;
        if (!t.pressedInside && !held) return true;
        int level = levelAt(screen);
        if (level < 0) {
            if (!t.pressedInside && held) closeFrom(0);
            t.pressedInside = false;
            return true;
        }
        t.pressedInside = false;
        Rect r = screenRectOf(t.levels[static_cast<size_t>(level)]);
        choose(static_cast<size_t>(level), t.levels[static_cast<size_t>(level)].panel->rowAt({screen.x - r.x, screen.y - r.y}));
        return true;
    }
    default:
        return true;
    }
}

bool scroll(Window::Private* w, const luma_scroll& e)
{
    Tracker& t = tracker();
    for (Level& l : t.levels)
        if (l.window == w->id && std::isfinite(e.dy)) l.panel->scrollBy(std::clamp(e.dy, -100.0f, 100.0f) * rowHeight());
    return true;
}

bool key(const KeyEvent& e)
{
    Tracker& t = tracker();
    EventLoop::Scope scope;
    if (t.choosing) return true;
    size_t top = t.levels.size() - 1;
    MenuPanel* panel = t.levels[top].panel;
    switch (e.code) {
    case KEY_UP: moveHot(-1); break;
    case KEY_DOWN: moveHot(1); break;
    case KEY_HOME: panel->setHot(-1); moveHot(1); break;
    case KEY_END: panel->setHot(-1); moveHot(-1); break;
    case KEY_RIGHT:
        if (panel->hot >= 0) openSubmenu(top, panel->hot, true);
        break;
    case KEY_LEFT:
        if (top > 0) closeFrom(top);
        break;
    case KEY_ESC:
        closeFrom(top);
        break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE:
        if (e.code == KEY_SPACE && !t.typed.empty() && EventLoop::get().now() - t.typedAt < typeMs) {
            typeTo(" ");
            break;
        }
        if (panel->hot < 0) break;
        if (panel->selectable(panel->hot) && !panel->items[static_cast<size_t>(panel->hot)].submenu.empty())
            openSubmenu(top, panel->hot, true);
        else choose(top, panel->hot);
        break;
    default:
        if (!e.text.empty() && !e.mods.ctrl && !e.mods.alt && !e.mods.super) typeTo(e.text);
    }
    return true;
}

}  // namespace menus

// --- Opening ------------------------------------------------------------------------------------
static void open(const Menu& menu, View* view, Rect anchor, luma_side side, float minWidth,
                 std::function<void()> closed)
{
    Window* window = view ? view->window() : nullptr;
    if (!window || menu.empty() || window->d->closing) {
        if (closed) closed();
        return;
    }
    EventLoop::Scope scope;
    menus::closeAll();
    Tracker& t = tracker();
    t.generation++;
    t.owner = window->d->id;
    t.closed = std::move(closed);
    t.pressedInside = t.moved = t.choosing = t.haveOpened = false;
    t.openedAt = EventLoop::get().now();
    t.typed.clear();
    // The grab moves to the menu; the button that opened it is finished.
    window->d->capture = nullptr;
    window->d->hideTooltip();
    bool keyboard = window->d->keyboardUsed;
    Point origin = view->toWindow({anchor.x, anchor.y});
    openLevel(window, {origin.x, origin.y, anchor.w, anchor.h}, side, menu.items, minWidth);
    if (keyboard && !t.levels.empty()) moveHot(1);
}
void Menu::popup(View* view, Point at, std::function<void()> closed) const
{
    open(*this, view, {at.x, at.y, 1, 1}, LUMA_BELOW, 0, std::move(closed));
}
void Menu::popupBelow(View* view, Rect anchor, float minWidth, std::function<void()> closed) const
{
    open(*this, view, {anchor.x, anchor.y - 4, anchor.w, anchor.h + 8}, LUMA_BELOW, minWidth, std::move(closed));
}

// --- Standard items --------------------------------------------------------------------------------
std::vector<MenuItem> standardEditItems()
{
    // The focused view understands the keys, so the menu "types" them.
    auto target = []() -> Window::Private* {
        for (size_t i = allWindows().size(); i-- > 0;)
            if (Window::Private* p = allWindows()[i]->d; p->active && !p->popup()) return p;
        return nullptr;
    };
    auto item = [target](const char* title, const char* keys, int code, const char* icon) {
        Shortcut s(keys);
        MenuItem m(tr(title), [target, s, code] {
            Window::Private* p = target();
            if (!p) return;
            KeyEvent e;
            e.code = code;
            e.base = s.base;
            e.mods = s.mods;
            p->key(e);
        }, s, icon);
        m.isEnabled = [target] {
            Window::Private* p = target();
            return p && p->focus;
        };
        return m;
    };
    return {item("Undo", "Ctrl+Z", KEY_Z, "symbols/undo"),
            item("Redo", "Ctrl+Shift+Z", KEY_Z, "symbols/redo"),
            MenuItem::line(),
            item("Cut", "Ctrl+X", KEY_X, "symbols/cut"),
            item("Copy", "Ctrl+C", KEY_C, "symbols/copy"),
            item("Paste", "Ctrl+V", KEY_V, "symbols/paste"),
            MenuItem::line(),
            item("Select all", "Ctrl+A", KEY_A, "symbols/select-all")};
}

}  // namespace mk
