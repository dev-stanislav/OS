// Trusted components: fixed surfaces, window and application lists, global
// keys, workspaces, screen capture.
#include <minikit/shell.h>

#include <sys/mman.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "../core/theme.h"
#include "private.h"

namespace mk::shell {

std::function<void()> onWindowsChanged, onAppsChanged, onWorkspaceChanged, onLayoutChanged;
std::function<void(uint32_t client)> onMenusChanged;
std::function<void(int action)> onSwitcher;
std::function<void(int idleSeconds)> onIdle;

namespace {

struct Hotkey {
    uint32_t id;
    int code;
    uint32_t mods;
    std::function<void(bool)> fn;
};
struct State {
    std::vector<WindowInfo> windows;
    std::vector<RunningApp> apps;
    std::map<uint32_t, std::string> menus;      // text of the menu bar by client
    std::vector<Hotkey> hotkeys;
    uint32_t nextHotkey = 1, switcher = 0;
    int workspace = 0, workspaces = 1, layout = 0;
    std::vector<std::string> layouts;
    std::vector<std::function<void(Image)>> captures;   // answered in order
    bool windowsPending = false, appsPending = false;
};
State& state()
{
    static State* s = new State;
    return *s;
}

int px(float v) { return static_cast<int>(std::floor(v * layoutScale + 0.5f)); }
luma_rect toPixels(Rect r)
{
    int x = px(r.x), y = px(r.y);
    return {x, y, px(r.x + r.w) - x, px(r.y + r.h) - y};
}
Rect toLogical(const luma_rect& r)
{
    return {static_cast<float>(r.x) / layoutScale, static_cast<float>(r.y) / layoutScale,
            static_cast<float>(r.w) / layoutScale, static_cast<float>(r.h) / layoutScale};
}

template <class T>
void send(const T& m)
{
    if (Connection* c = connection()) c->send(&m, sizeof(m));
}

// One notification for a burst of messages.
void changed(bool State::*pending, std::function<void()>& listener)
{
    if (state().*pending) return;
    state().*pending = true;
    EventLoop::get().post([pending, &listener] {
        state().*pending = false;
        std::function<void()> f = listener;
        if (f) f();
    });
}

Image captured(const luma_captured& m, int fd)
{
    if (fd < 0 || m.width <= 0 || m.height <= 0 || m.width > 16384 || m.height > 16384) return {};
    size_t row = static_cast<size_t>(m.width) * 4, bytes = row * static_cast<size_t>(m.height);
    struct stat st = {};
    if (fstat(fd, &st) != 0 || static_cast<uint64_t>(st.st_size) < bytes) return {};
    void* data = mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) return {};
    Image image;
    if (gfx_surface* s = gfx_surface_create(m.width, m.height)) {
        for (int y = 0; y < m.height; y++)
            memcpy(s->pixels + static_cast<ptrdiff_t>(y) * s->stride,
                   static_cast<const char*>(data) + row * static_cast<size_t>(y), row);
        image = Image(s);
    }
    munmap(data, bytes);
    return image;
}

bool handle(const luma_header* m, size_t size, int fd)
{
    State& s = state();
    auto as = [m, size]<class T>(const T*& out) {
        out = size >= sizeof(T) ? reinterpret_cast<const T*>(m) : nullptr;
        return out != nullptr;
    };
    switch (m->type) {
    case LUMA_INFO_WINDOW: {
        const luma_info_window* i;
        if (!as(i)) return false;
        WindowInfo info;
        info.id = i->h.window;
        info.client = i->client;
        info.pid = i->pid;
        info.title = readText(i->title);
        info.kind = static_cast<luma_kind>(i->kind);
        info.state = i->state;
        info.workspace = i->workspace;
        info.order = i->order;
        info.frame = toLogical(i->rect);
        auto at = std::find_if(s.windows.begin(), s.windows.end(), [&](const WindowInfo& w) { return w.id == info.id; });
        if (at != s.windows.end()) *at = std::move(info);
        else s.windows.push_back(std::move(info));
        std::stable_sort(s.windows.begin(), s.windows.end(),
                         [](const WindowInfo& a, const WindowInfo& b) { return a.order < b.order; });
        changed(&State::windowsPending, onWindowsChanged);
        return true;
    }
    case LUMA_INFO_WINDOW_GONE:
        std::erase_if(s.windows, [m](const WindowInfo& w) { return w.id == m->window; });
        changed(&State::windowsPending, onWindowsChanged);
        return true;
    case LUMA_INFO_APP: {
        const luma_info_app* i;
        if (!as(i)) return false;
        RunningApp app;
        app.client = i->h.window;
        app.pid = i->pid;
        app.id = readText(i->app_id);
        app.name = readText(i->app_name);
        app.badge = readText(i->badge);
        app.active = i->active != 0;
        app.responding = i->responding != 0;
        if (app.active)
            for (RunningApp& other : s.apps) other.active = false;
        auto at = std::find_if(s.apps.begin(), s.apps.end(), [&](const RunningApp& a) { return a.client == app.client; });
        if (at != s.apps.end()) *at = std::move(app);
        else s.apps.push_back(std::move(app));
        changed(&State::appsPending, onAppsChanged);
        return true;
    }
    case LUMA_INFO_APP_GONE:
        std::erase_if(s.apps, [m](const RunningApp& a) { return a.client == m->window; });
        s.menus.erase(m->window);
        changed(&State::appsPending, onAppsChanged);
        return true;
    case LUMA_INFO_MENU: {
        const luma_info_menu* i;
        if (!as(i)) return false;
        size_t length = std::min<size_t>(i->length, size - sizeof(*i));
        s.menus[m->window].assign(i->text, length);
        std::function<void(uint32_t)> f = onMenusChanged;
        if (f) f(m->window);
        return true;
    }
    case LUMA_INFO_WORKSPACE: {
        const luma_workspace* w;
        if (!as(w)) return false;
        s.workspaces = static_cast<int>(std::clamp<uint32_t>(w->count, 1, 64));
        s.workspace = static_cast<int>(std::min<uint32_t>(w->current, static_cast<uint32_t>(s.workspaces - 1)));
        std::function<void()> f = onWorkspaceChanged;
        if (f) f();
        return true;
    }
    case LUMA_INFO_LAYOUT: {
        const luma_layout* l;
        if (!as(l)) return false;
        s.layouts.clear();
        for (uint32_t i = 0; i < std::min<uint32_t>(l->count, 8); i++) s.layouts.push_back(readText(l->names[i]));
        s.layout = s.layouts.empty() ? 0 : static_cast<int>(std::min<size_t>(l->current, s.layouts.size() - 1));
        std::function<void()> f = onLayoutChanged;
        if (f) f();
        return true;
    }
    case LUMA_HOTKEY: {
        const luma_shell_hotkey* h;
        if (!as(h)) return false;
        for (const Hotkey& key : s.hotkeys)
            if (key.id == h->id) {
                std::function<void(bool)> f = key.fn;
                if (f) f(h->down != 0);
                return true;
            }
        return false;
    }
    case LUMA_SWITCHER: {
        const luma_switcher* w;
        if (!as(w)) return false;
        s.switcher = w->h.window;
        std::function<void(int)> f = onSwitcher;
        if (f && w->action >= 1 && w->action <= 5) f(static_cast<int>(w->action));
        return true;
    }
    case LUMA_IDLE: {
        const luma_idle* i;
        if (!as(i)) return false;
        std::function<void(int)> f = onIdle;
        if (f) f(static_cast<int>(std::min<uint32_t>(i->seconds, 0x7fffffff)));
        return true;
    }
    case LUMA_CAPTURED: {
        const luma_captured* c;
        if (!as(c) || s.captures.empty()) return false;
        std::function<void(Image)> done = std::move(s.captures.front());
        s.captures.erase(s.captures.begin());
        if (done) done(captured(*c, fd));
        return true;
    }
    default:
        return false;
    }
}

void listen()
{
    if (Application::Private* a = appPrivate()) a->shellMessage = handle;
}

}  // namespace

// --- Surfaces -------------------------------------------------------------------------------
Window* createSurface(luma_kind kind, Rect frame, std::string title)
{
    listen();
    WindowOptions o;
    o.title = std::move(title);
    o.size = {frame.w, frame.h};
    o.style = WindowStyle::Borderless;
    o.resizable = false;
    Window* w = Window::create(std::move(o));
    Window::Private* p = w->d;
    p->kind = kind;
    p->flags = LUMA_WF_NO_SHADOW | LUMA_WF_ALL_WORKSPACES | LUMA_WF_NO_ANIMATION;
    // Clicks on the desktop's furniture leave the keyboard with the application.
    if (kind == LUMA_KIND_DOCK || kind == LUMA_KIND_PANEL || kind == LUMA_KIND_NOTIFICATION) p->flags |= LUMA_WF_NO_FOCUS;
    p->radius = 0;
    p->drawsBackground = false;
    luma_rect r = toPixels(frame);
    p->wantedPosition = {r.x, r.y, r.w, r.h};
    return w;
}
void moveSurface(Window* w, Rect frame)
{
    if (!w || w->d->closing) return;
    luma_rect r = toPixels(frame);
    w->d->wantedPosition = {r.x, r.y, r.w, r.h};
    if (!w->d->shown) {
        w->d->options.size = {frame.w, frame.h};
        return;
    }
    if (!connection()) {
        w->d->screenRect = {r.x, r.y, r.w, r.h};
        w->resize({frame.w, frame.h});
        return;
    }
    auto m = message<luma_window_geometry>(LUMA_WINDOW_GEOMETRY, w->d->id);
    m.rect = r;
    send(m);
}
void setMaterials(Window* w, std::vector<Material> materials)
{
    if (!w || w->d->closing) return;
    std::vector<luma_material> items;
    for (const Material& m : materials)
        items.push_back({toPixels(m.rect), px(m.radius), static_cast<uint32_t>(m.kind)});
    w->d->customMaterials = std::move(items);
    w->d->updateMaterials();
}
void setInputRegion(Window* w, std::vector<Rect> rects)
{
    if (!w || w->d->closing || !connection() || !w->d->created) return;
    if (rects.size() > LUMA_MAX_RECTS) rects.resize(LUMA_MAX_RECTS);
    std::vector<luma_rect> items;
    for (const Rect& r : rects) items.push_back(toPixels(r));
    auto m = message<luma_window_input>(LUMA_WINDOW_INPUT, w->d->id);
    m.count = static_cast<uint32_t>(items.size());
    connection()->send(&m, sizeof(m), items.data(), items.size() * sizeof(luma_rect));
}
void reserveEdge(Window* w, int edge, float size)
{
    if (!w || w->d->closing) return;
    auto m = message<luma_shell_reserve>(LUMA_SHELL_RESERVE, w->d->id);
    m.edge = static_cast<uint32_t>(edge);
    m.size = px(size);
    send(m);
}

// --- Lists ------------------------------------------------------------------------------------
void subscribe()
{
    listen();
    luma_header m = {LUMA_SHELL_SUBSCRIBE, 0, 0};
    send(m);
}
const std::vector<WindowInfo>& windows() { return state().windows; }
const std::vector<RunningApp>& apps() { return state().apps; }
const RunningApp* activeApp()
{
    for (const RunningApp& a : state().apps)
        if (a.active) return &a;
    return nullptr;
}
void windowAction(uint32_t window, luma_shell_window_action action, uint32_t value)
{
    auto m = message<luma_shell_window>(LUMA_SHELL_WINDOW, window);
    m.action = action;
    m.value = value;
    send(m);
}
void appAction(uint32_t client, luma_shell_app_action action)
{
    auto m = message<luma_shell_app>(LUMA_SHELL_APP, client);
    m.action = action;
    send(m);
}
void setIconRect(uint32_t window, Rect onScreen)
{
    auto m = message<luma_shell_icon_rect>(LUMA_SHELL_ICON_RECT, window);
    m.rect = toPixels(onScreen);
    send(m);
}

// --- Menu bars of applications ----------------------------------------------------------------------
std::vector<MenuItem> parseMenus(std::string_view text, std::function<void(uint32_t item)> choose);

std::vector<MenuItem> appMenus(uint32_t client)
{
    auto at = state().menus.find(client);
    if (at == state().menus.end()) return {};
    return parseMenus(at->second, [client](uint32_t item) {
        auto m = message<luma_shell_menu_action>(LUMA_SHELL_MENU_ACTION, client);
        m.item = item;
        send(m);
    });
}
void appMenuOpening(uint32_t client)
{
    auto m = message<luma_shell_menu_action>(LUMA_SHELL_MENU_ACTION, client);
    m.item = 0;
    send(m);
}

// The text comes from any application: wrong lines are skipped, depth and
// length are limited.
std::vector<MenuItem> parseMenus(std::string_view text, std::function<void(uint32_t)> choose)
{
    constexpr int deepest = 8;
    std::vector<MenuItem> result;
    // Path to the list that takes items of each depth, as indices: the vectors
    // move while they grow.
    std::vector<size_t> path;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        std::string_view line = text.substr(at, end == std::string_view::npos ? end : end - at);
        at = end == std::string_view::npos ? text.size() : end + 1;
        std::string_view fields[6];
        size_t from = 0;
        int n = 0;
        for (; n < 6; n++) {
            size_t tab = n == 5 ? std::string_view::npos : line.find('\t', from);
            fields[n] = line.substr(from, tab == std::string_view::npos ? tab : tab - from);
            if (tab == std::string_view::npos) { n++; break; }
            from = tab + 1;
        }
        int64_t depth = 0, id = 0;
        if (n != 6 || !base::parseInt(fields[0], &depth) || !base::parseInt(fields[1], &id) || depth < 0 ||
            depth > deepest || static_cast<size_t>(depth) > path.size() || id < 0 || id > 0xffffffffll)
            continue;
        MenuItem item;
        item.separator = fields[2].find('-') != std::string_view::npos;
        item.enabled = fields[2].find('d') == std::string_view::npos;
        item.checked = fields[2].find('c') != std::string_view::npos;
        item.shortcut = Shortcut(std::string(fields[3]).c_str());
        if (!fields[4].empty()) item.icon = Icon(std::string(fields[4]));
        item.title = std::string(fields[5]);
        if (!base::utf8Valid(item.title)) continue;
        if (id > 0) item.action = [choose, id] { choose(static_cast<uint32_t>(id)); };
        path.resize(static_cast<size_t>(depth));
        std::vector<MenuItem>* list = &result;
        for (size_t i : path) list = &(*list)[i].submenu;
        list->push_back(std::move(item));
        path.push_back(list->size() - 1);
    }
    return result;
}

// --- Keys -----------------------------------------------------------------------------------------------
void setHotkey(int code, Mods mods, std::function<void(bool down)> fn)
{
    listen();
    uint32_t bits = (mods.shift ? LUMA_MOD_SHIFT : 0u) | (mods.ctrl ? LUMA_MOD_CTRL : 0u) |
                    (mods.alt ? LUMA_MOD_ALT : 0u) | (mods.super ? LUMA_MOD_SUPER : 0u);
    for (Hotkey& h : state().hotkeys)
        if (h.code == code && h.mods == bits) {
            h.fn = std::move(fn);
            return;
        }
    state().hotkeys.push_back({state().nextHotkey++, code, bits, std::move(fn)});
    auto m = message<luma_shell_hotkey>(LUMA_SHELL_HOTKEY);
    m.id = state().hotkeys.back().id;
    m.code = static_cast<uint32_t>(code);
    m.mods = bits;
    send(m);
}
void setHotkey(Shortcut s, std::function<void(bool down)> fn)
{
    int code = s.code ? s.code : keyCodeOf(s.base);
    if (code) setHotkey(code, s.mods, std::move(fn));
}

// --- Workspaces, layouts, lock, capture -------------------------------------------------------------------
uint32_t switcherWindow() { return state().switcher; }
int workspace() { return state().workspace; }
int workspaceCount() { return state().workspaces; }
void setWorkspace(int index, int count)
{
    auto m = message<luma_workspace>(LUMA_SHELL_WORKSPACE);
    m.count = static_cast<uint32_t>(count > 0 ? count : state().workspaces);
    m.current = static_cast<uint32_t>(std::max(0, index));
    send(m);
}
void showOverview(luma_overview mode)
{
    auto m = message<luma_value>(LUMA_SHELL_OVERVIEW);
    m.value = mode;
    send(m);
}
std::vector<std::string> keyboardLayouts() { return state().layouts; }
int keyboardLayout() { return state().layout; }
void setKeyboardLayout(int index)
{
    auto m = message<luma_layout>(LUMA_SHELL_LAYOUT);
    m.current = static_cast<uint32_t>(std::max(0, index));
    send(m);
}
void setLocked(bool locked)
{
    auto m = message<luma_value>(LUMA_SHELL_LOCK);
    m.value = locked;
    send(m);
}
void capture(uint32_t window, Rect rect, bool cursor, std::function<void(Image)> done)
{
    if (!connection()) {
        if (done) done({});
        return;
    }
    listen();
    auto m = message<luma_shell_capture>(LUMA_SHELL_CAPTURE, window);
    if (!rect.empty()) m.rect = toPixels(rect);
    m.include_cursor = cursor;
    state().captures.push_back(std::move(done));
    send(m);
}

}  // namespace mk::shell
