#include <minikit/minikit.h>

#include <errno.h>
#include <poll.h>
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <cstring>

#include "../core/theme.h"
#include "private.h"

namespace mk {

static Application::Private* current;

Application::Private* appPrivate() { return current; }
Connection* connection() { return current && current->connection.connected() ? &current->connection : nullptr; }

Size screenSizeLogical()
{
    if (current && current->screen.width > 0)
        return {static_cast<float>(current->screen.width) / layoutScale,
                static_cast<float>(current->screen.height) / layoutScale};
    return {1280, 800};
}

// --- Starting ------------------------------------------------------------------------------
static bool parseToken(const char* text, uint8_t (&token)[16])
{
    if (!text || strlen(text) != 32) return false;
    for (int i = 0; i < 32; i++) {
        char c = text[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return false;
        token[i / 2] = static_cast<uint8_t>(token[i / 2] << 4 | v);
    }
    return true;
}

void Application::Private::connect()
{
    if (!connection.open()) {
        fprintf(stderr, "%s: cannot connect to the window server: %s\n", id.c_str(), strerror(errno));
        exit(1);
    }
    connection.onMessage = [this](const luma_header* m, size_t size, int fd) { handle(m, size, fd); };
    connection.onLost = [this](const char* reason) { lost(reason); };
    auto hello = message<luma_hello>(LUMA_HELLO);
    hello.version = LUMA_PROTOCOL_VERSION;
    parseToken(getenv("LUMA_TOKEN"), hello.token);
    copyText(hello.app_id, id);
    copyText(hello.app_name, info.name.empty() ? id : info.name);
    connection.send(&hello, sizeof(hello));
    // Everything needs the size and scale of the screen, so wait for them.
    EventLoop& loop = EventLoop::get();
    uint64_t limit = loop.now() + 15000;
    while (!welcomed && !loop.quitting() && loop.now() < limit) loop.iterate(1000);
    if (!welcomed) {
        if (!loop.quitting()) fprintf(stderr, "%s: the window server does not answer\n", id.c_str());
        exit(1);
    }
}

void Application::Private::lost(const char* reason)
{
    fprintf(stderr, "%s: connection to the window server lost: %s\n", id.c_str(), reason);
    EventLoop::get().quit(1);
}

Application::Application(const char* id, int argc, char** argv) : d(new Private(this))
{
    current = d;
    d->id = id;
    if (!base::findApp(d->id, &d->info)) {
        d->info.id = d->info.name = d->id;
    } else {
        base::loadTranslations(d->info.bundle + "/" + base::language() + ".lang");
    }
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg.empty() || arg[0] == '-') continue;
        // Relative paths belong to the directory the program was started in.
        if (arg[0] != '/' && arg.find("://") == std::string::npos) {
            char here[1024];
            if (getcwd(here, sizeof(here))) arg = base::pathNormalize(base::pathJoin(here, arg));
        }
        d->files.push_back(std::move(arg));
    }
    reloadTheme();
    EventLoop::get().beforeWait = [p = d] { return p->beforeWait(); };
    d->watchTheme();
    d->connect();
    startInspector();
}

Application::~Application()
{
    stopInspector();
    menus::closeAll();
    {
        EventLoop::Scope scope;
        std::vector<Window*> list = allWindows();
        for (Window* w : list) w->destroy();
    }
    EventLoop& loop = EventLoop::get();
    loop.beforeWait = nullptr;
    if (d->themeWatch) loop.unwatch(d->themeWatch);
    if (d->themeTimer) loop.stopTimer(d->themeTimer);
    d->connection.flush();
    d->connection.close();
    { EventLoop::Scope flush; }
    current = nullptr;
    delete d;
}

Application& Application::get() { return *current->app; }
const std::string& Application::id() const { return d->id; }
const base::AppInfo& Application::info() const { return d->info; }
std::string Application::resource(const std::string& name) const
{
    std::string bundle = d->info.bundle.empty() ? base::rootPath("/Applications/" + d->id + ".miniapp") : d->info.bundle;
    // Resources may be kept in a directory of their own.
    std::string inside = base::pathJoin(bundle, "resources/" + name);
    return base::exists(inside) ? inside : base::pathJoin(bundle, name);
}
Size Application::screenSize() const { return screenSizeLogical(); }
Rect Application::workArea() const
{
    const luma_rect& w = d->screen.work;
    return {static_cast<float>(w.x) / layoutScale, static_cast<float>(w.y) / layoutScale,
            static_cast<float>(w.w) / layoutScale, static_cast<float>(w.h) / layoutScale};
}

// --- Running ----------------------------------------------------------------------------------
int Application::run()
{
    EventLoop& loop = EventLoop::get();
    if (!loop.quitting()) {
        EventLoop::Scope scope;
        if (!d->files.empty() && onOpen) onOpen(d->files);
        else if (onLaunch) onLaunch();
    }
    return loop.run();
}

int Application::Private::beforeWait()
{
    // Windows closed by an animation step are deleted when the scope ends.
    EventLoop::Scope scope;
    if (menuDirty) sendMenuBar(false);
    int wait = -1;
    std::vector<Window*> list = allWindows();
    for (Window* w : list) {
        int ms = w->d->drawFrame();
        if (ms >= 0 && (wait < 0 || ms < wait)) wait = ms;
    }
    tickAnimations(nullptr);                // of views outside of any window
    return wait;
}

std::vector<Window*> Application::windows() const
{
    std::vector<Window*> result;
    for (Window* w : allWindows())
        if (!w->d->popup() && !w->d->closing) result.push_back(w);
    return result;
}
Window* Application::activeWindow() const
{
    for (size_t i = d->focusHistory.size(); i-- > 0;)
        if (!d->focusHistory[i]->closing) return d->focusHistory[i]->window;
    return nullptr;
}

void Application::quit()
{
    if (d->quitting) return;
    EventLoop::Scope scope;
    d->quitWaitsFor = 0;
    if (onQuit) {
        std::function<bool()> ask = onQuit;
        if (!ask()) return;
    }
    for (Window* w : windows()) {
        if (w->d->closing) continue;
        if (w->onClose) {
            std::function<bool()> ask = w->onClose;
            if (!ask()) {
                // It probably shows "Save changes?".  When the window closes
                // after all, quitting goes on.
                if (!w->d->closing) {
                    d->quitWaitsFor = w->d->id;
                    return;
                }
            }
        }
        w->destroy();
    }
    d->quitting = true;
    EventLoop::get().quit(0);
}

void Application::Private::windowClosed()
{
    if (quitting) return;
    // After the current event: onClosed may open the next window.
    EventLoop::get().post([this] {
        if (current != this || quitting) return;
        if (quitWaitsFor && !findWindow(quitWaitsFor)) return app->quit();
        if (!app->quitWithLastWindow) return;
        for (Window* w : allWindows())
            if (!w->d->popup() && w->d->shown) return;
        app->quit();
    });
}

void Application::Private::hide()
{
    for (Window* w : app->windows())
        if (w->d->shown) w->d->appHidden = true, w->d->setState(0, LUMA_STATE_VISIBLE);
}
void Application::Private::unhide()
{
    for (Window* w : app->windows())
        if (w->d->appHidden) w->d->appHidden = false, w->d->setState(LUMA_STATE_VISIBLE, 0);
    if (Window* w = app->activeWindow()) w->activate();
    else if (std::vector<Window*> all = app->windows(); !all.empty()) all.back()->activate();
}

// --- Appearance ----------------------------------------------------------------------------------
void Application::Private::watchTheme()
{
    EventLoop& loop = EventLoop::get();
    if (int fd = themeWatchFd(); fd >= 0 && !themeWatch)
        themeWatch = loop.watch(fd, true, false, [this] { themeMayHaveChanged(); });
    if (themeTimer) loop.stopTimer(themeTimer);
    themeTimer = 0;
    if (int ms = msUntilThemeChange(); ms >= 0)
        themeTimer = loop.startTimer(std::min(ms, 3600 * 1000), false, [this] {
            themeTimer = 0;
            themeMayHaveChanged();
        });
}
void Application::Private::themeMayHaveChanged()
{
    bool changed = reloadTheme();
    watchTheme();
    if (!changed) return;
    EventLoop::Scope scope;
    std::vector<Window*> list = allWindows();
    for (Window* w : list) {
        w->d->root->themeChanged();
        w->d->updateMaterials();
        w->d->damageAll();
    }
}

void Application::Private::screenChanged(const luma_screen& s)
{
    float before = layoutScale;
    screen = s;
    // Untrusted numbers: a scale of 0 or NaN would break every size.
    screen.width = std::clamp(s.width, 1, 16384);
    screen.height = std::clamp(s.height, 1, 16384);
    screen.scale = std::isfinite(s.scale) ? std::clamp(s.scale, 0.5f, 4.0f) : 1;
    welcomed = true;
    if (screen.scale == before) return;
    layoutScale = screen.scale;
    std::vector<Window*> list = allWindows();
    for (Window* w : list) w->d->scaleChanged(before);
}

// --- Messages ---------------------------------------------------------------------------------------
static size_t minimumSize(uint16_t type)
{
    switch (type) {
    case LUMA_WELCOME: case LUMA_SCREEN: return sizeof(luma_screen);
    case LUMA_CONFIGURE: return sizeof(luma_configure);
    case LUMA_BUFFER_RELEASE: return sizeof(luma_buffer);
    case LUMA_POINTER: return sizeof(luma_pointer);
    case LUMA_SCROLL: return sizeof(luma_scroll);
    case LUMA_KEY: return sizeof(luma_key);
    case LUMA_MENU_ACTION: case LUMA_OPEN_RESULT: case LUMA_DRAG_ENDED: return sizeof(luma_value);
    case LUMA_CLIPBOARD_CHANGED: case LUMA_CLIPBOARD_DATA: case LUMA_DRAG_ENTER: case LUMA_DRAG_MOVE:
    case LUMA_DRAG_DROP: return sizeof(luma_data);
    case LUMA_OPEN: return sizeof(luma_app_open);
    case LUMA_ERROR: return sizeof(luma_error);
    default: return sizeof(luma_header);
    }
}

static Mods dragMods(uint32_t m)
{
    Mods mods;
    mods.shift = m & LUMA_MOD_SHIFT;
    mods.ctrl = m & LUMA_MOD_CTRL;
    mods.alt = m & LUMA_MOD_ALT;
    mods.super = m & LUMA_MOD_SUPER;
    return mods;
}

void Application::Private::handle(const luma_header* m, size_t size, int fd)
{
    if (size < minimumSize(m->type)) return;
    if (m->type >= LUMA_INFO_WINDOW) {
        if (shellMessage) shellMessage(m, size, fd);
        return;
    }
    Window::Private* w = m->window ? findWindow(m->window) : nullptr;
    if (w && w->closing) w = nullptr;
    auto sendValue = [this, m](uint16_t type, uint32_t value) {
        auto v = message<luma_value>(type, m->window);
        v.value = value;
        connection.send(&v, sizeof(v));
    };
    switch (m->type) {
    case LUMA_WELCOME:
    case LUMA_SCREEN:
        screenChanged(*reinterpret_cast<const luma_screen*>(m));
        break;
    case LUMA_CONFIGURE:
        if (w) w->configure(*reinterpret_cast<const luma_configure*>(m));
        break;
    case LUMA_CLOSE:
        if (w) w->popup() ? w->window->destroy() : w->window->close();
        break;
    case LUMA_FRAME:
        if (w) w->framePending = false;
        break;
    case LUMA_BUFFER_RELEASE: {
        uint32_t buffer = reinterpret_cast<const luma_buffer*>(m)->buffer;
        // The message need not name the window: buffers belong to the connection.
        for (Window* each : allWindows()) each->d->bufferReleased(buffer);
        if (buffer && buffer == drag.iconBuffer && !drag.active) drag.icon.release();
        break;
    }
    case LUMA_POINTER: {
        const luma_pointer& e = *reinterpret_cast<const luma_pointer*>(m);
        if (w && w->id == quitWaitsFor && e.kind == LUMA_POINTER_DOWN) quitWaitsFor = 0;     // the user stays
        if (w) w->pointerEvent(e);
        break;
    }
    case LUMA_SCROLL:
        if (w) w->scrollEvent(*reinterpret_cast<const luma_scroll*>(m));
        break;
    case LUMA_KEY:
        if (w && w->id == quitWaitsFor) quitWaitsFor = 0;
        if (w) w->keyEvent(*reinterpret_cast<const luma_key*>(m));
        break;
    case LUMA_POPUP_DONE:
        if (w && w->popup()) w->window->destroy();
        break;
    case LUMA_MENU_ACTION:
        menuAction(reinterpret_cast<const luma_value*>(m)->value);
        break;
    case LUMA_MENU_OPENING:
        sendMenuBar(true);
        break;
    case LUMA_CLIPBOARD_CHANGED:
        clipboardFormats = unpackBundle(*reinterpret_cast<const luma_data*>(m), -1);
        if (clipboard::onChange) clipboard::onChange();
        break;
    case LUMA_CLIPBOARD_DATA: {
        DataBundle data = unpackBundle(*reinterpret_cast<const luma_data*>(m), fd);
        if (clipboardWaits.empty()) break;
        // Answers come in the order of the requests.
        ClipboardWait wait = std::move(clipboardWaits.front());
        clipboardWaits.erase(clipboardWaits.begin());
        const std::string* bytes = data.get(wait.mime.c_str());
        if (wait.done) wait.done(bytes ? *bytes : "");
        break;
    }
    case LUMA_DRAG_ENTER:
        dragData = unpackBundle(*reinterpret_cast<const luma_data*>(m), -1);
        [[fallthrough]];
    case LUMA_DRAG_MOVE: {
        const luma_data& e = *reinterpret_cast<const luma_data*>(m);
        Point p = {static_cast<float>(e.x) / layoutScale, static_cast<float>(e.y) / layoutScale};
        int action = w ? w->dragOver(p, dragData, static_cast<int>(e.actions & 7), dragMods(e.mods)) : 0;
        sendValue(LUMA_DRAG_STATUS, static_cast<uint32_t>(action));
        break;
    }
    case LUMA_DRAG_LEAVE:
        if (w) w->dragLeave();
        dragData = {};
        break;
    case LUMA_DRAG_DROP: {
        const luma_data& e = *reinterpret_cast<const luma_data*>(m);
        Point p = {static_cast<float>(e.x) / layoutScale, static_cast<float>(e.y) / layoutScale};
        DataBundle data = unpackBundle(e, fd);
        int action = w ? w->drop(p, data, static_cast<int>(e.actions & 7), dragMods(e.mods)) : 0;
        sendValue(LUMA_DRAG_FINISH, static_cast<uint32_t>(action));
        dragData = {};
        break;
    }
    case LUMA_DRAG_ENDED: {
        if (!drag.active) break;
        drag.active = false;
        drag.memory.release();
        std::function<void(int)> done = std::move(drag.done);
        bool alive = static_cast<bool>(drag.source);
        drag.done = nullptr;
        drag.source = nullptr;
        if (drag.iconBuffer) {
            auto b = message<luma_buffer>(LUMA_BUFFER_DESTROY);
            b.buffer = drag.iconBuffer;
            connection.send(&b, sizeof(b));
            drag.icon.release();
            drag.iconBuffer = 0;
        }
        if (done && alive) done(static_cast<int>(reinterpret_cast<const luma_value*>(m)->value & 7));
        break;
    }
    case LUMA_OPEN: {
        const luma_app_open& o = *reinterpret_cast<const luma_app_open*>(m);
        size_t length = std::min<size_t>(o.length, size - sizeof(o));
        std::vector<std::string> list = base::split(std::string_view(o.payload, length), '\0', false);
        if (list.empty() || !app->onOpen) {
            unhide();
            if (app->onActivate) app->onActivate();
        } else {
            app->onOpen(list);
        }
        break;
    }
    case LUMA_QUIT:
        app->quit();
        break;
    case LUMA_PING: {
        luma_header pong = {LUMA_PONG, 0, 0};
        connection.send(&pong, sizeof(pong));
        break;
    }
    case LUMA_ERROR: {
        const luma_error& e = *reinterpret_cast<const luma_error*>(m);
        fprintf(stderr, "%s: the window server refused request %u: %s (%s)\n", id.c_str(), e.request,
                readText(e.text).c_str(), strerror(static_cast<int>(e.code & 0xfff)));
        break;
    }
    default:
        break;                              // from a newer server
    }
}

// --- The menu bar --------------------------------------------------------------------------------------
void Application::setMenus(std::vector<MenuItem> menus)
{
    d->userMenus = std::move(menus);
    d->menuDirty = true;
}
void Application::updateMenus() { d->menuDirty = true; }

void Application::Private::buildMenuBar()
{
    const std::string name = info.name.empty() ? id : info.name;
    std::vector<MenuItem> bar;
    std::vector<MenuItem> own;
    own.push_back(MenuItem(base::format(tr("About %s"), name.c_str()), [this] { showAbout(app->activeWindow()); }));
    if (app->onSettings) {
        own.push_back(MenuItem::line());
        own.push_back(MenuItem(tr("Settings..."), app->onSettings, "Ctrl+,"));
    }
    own.push_back(MenuItem::line());
    own.push_back(MenuItem(base::format(tr("Hide %s"), name.c_str()), [this] { hide(); }, "Super+H"));
    own.push_back(MenuItem(base::format(tr("Quit %s"), name.c_str()), [this] { app->quit(); }, "Ctrl+Q"));
    bar.push_back(MenuItem(name, std::move(own)));
    for (const MenuItem& m : userMenus) bar.push_back(m);

    KeyEvent closeKey;
    closeKey.code = KEY_W;
    closeKey.base = 'w';
    closeKey.mods.ctrl = true;
    bool hasClose = false;
    auto search = [&](auto& self, const std::vector<MenuItem>& items) -> void {
        for (const MenuItem& i : items) {
            hasClose |= i.shortcut && i.shortcut.matches(closeKey);
            self(self, i.submenu);
        }
    };
    search(search, userMenus);

    auto withWindow = [this](void (Window::*action)(), uint32_t flag) {
        return std::pair{std::function<void()>([this, action] { if (Window* w = app->activeWindow()) (w->*action)(); }),
                         std::function<bool()>([this, flag] {
                             Window* w = app->activeWindow();
                             return w && w->isVisible() && (!flag || (w->d->flags & flag));
                         })};
    };
    std::vector<MenuItem> window;
    auto addItem = [&](const char* title, const char* keys, void (Window::*action)(), uint32_t flag) {
        auto [run, enabled] = withWindow(action, flag);
        window.push_back(MenuItem(tr(title), run, keys).enableIf(enabled));
    };
    addItem("Minimise", "Ctrl+M", &Window::minimize, LUMA_WF_MINIMIZABLE);
    addItem("Maximise", "", &Window::toggleZoom, LUMA_WF_ZOOMABLE);
    addItem("Full screen", "F11", &Window::toggleFullscreen, LUMA_WF_ZOOMABLE);
    if (!hasClose) addItem("Close window", "Ctrl+W", &Window::close, LUMA_WF_CLOSABLE);
    std::vector<MenuItem> list;
    for (Window* w : app->windows()) {
        if (!w->d->shown || w->title().empty() || w->d->kind != LUMA_KIND_NORMAL) continue;
        MenuItem m(w->title(), [wid = w->d->id] {
            if (Window::Private* p = findWindow(wid)) p->window->activate();
        });
        m.isChecked = [this, wid = w->d->id] {
            Window* active = app->activeWindow();
            return active && active->d->id == wid;
        };
        list.push_back(std::move(m));
    }
    if (list.size() > 1)
        window.push_back(MenuItem(tr("Next window"), [this] {
            // The one that was active longest ago comes to the front.
            for (Window::Private* p : focusHistory)
                if (!p->closing && p->kind == LUMA_KIND_NORMAL) return p->window->activate();
        }, "Ctrl+`"));
    if (!list.empty()) {
        window.push_back(MenuItem::line());
        for (MenuItem& m : list) window.push_back(std::move(m));
    }
    bar.push_back(MenuItem(tr("Window"), std::move(window)));
    if (app->onHelp) {
        std::vector<MenuItem> help;
        help.push_back(MenuItem(base::format(tr("%s help"), name.c_str()), app->onHelp, "F1"));
        bar.push_back(MenuItem(tr("Help"), std::move(help)));
    }
    menuBar = std::move(bar);
}

std::string serializeMenus(std::vector<MenuItem>& items, uint32_t firstId,
                           std::vector<Application::Private::MenuAction>* actions)
{
    std::string out;
    bool full = false;
    auto clean = [](const std::string& s) {
        std::string r = s;
        for (char& c : r)
            if (static_cast<unsigned char>(c) < 32) c = ' ';
        return r;
    };
    auto walk = [&](auto& self, std::vector<MenuItem>& list, int depth) -> void {
        for (MenuItem& i : list) {
            if (full) return;
            std::string flags;
            uint32_t id = 0;
            if (i.separator) flags += '-';
            if (!i.enabled) flags += 'd';
            if (i.checked) flags += 'c';
            if (!i.submenu.empty() || depth == 0) flags += 's';
            else if (!i.separator) {
                actions->push_back({i.action, i.isEnabled, i.enabled});
                id = firstId + static_cast<uint32_t>(actions->size()) - 1;
            }
            std::string line = base::format("%d\t%u\t", depth, id) + flags + '\t' + i.shortcut.display() + '\t' +
                               clean(i.icon.name()) + '\t' + clean(i.title) + '\n';
            if (out.size() + line.size() > LUMA_MAX_MESSAGE - sizeof(luma_text)) {
                full = true;                // never half a line
                return;
            }
            out += line;
            if (!i.submenu.empty()) self(self, i.submenu, depth + 1);
        }
    };
    walk(walk, items, 0);
    return out;
}

void Application::Private::sendMenuBar(bool force)
{
    buildMenuBar();
    menuDirty = false;
    menus::refresh(menuBar);
    SentMenu next;
    next.firstId = sentMenu.firstId;
    next.text = serializeMenus(menuBar, next.firstId, &next.actions);
    if (next.text == sentMenu.text) {
        sentMenu.actions = std::move(next.actions);         // same layout, newer functions
        if (!force) return;
    } else {
        next.firstId = sentMenu.firstId + static_cast<uint32_t>(sentMenu.actions.size());
        if (next.firstId > 0x7fff0000u) next.firstId = 1;
        next.actions.clear();
        next.text = serializeMenus(menuBar, next.firstId, &next.actions);
        olderMenu = std::move(sentMenu);
        sentMenu = std::move(next);
    }
    auto m = message<luma_text>(LUMA_SET_MENU);
    m.length = static_cast<uint32_t>(sentMenu.text.size());
    connection.send(&m, sizeof(m), sentMenu.text.data(), sentMenu.text.size());
}

void Application::Private::menuAction(uint32_t item)
{
    for (SentMenu* menu : {&sentMenu, &olderMenu}) {
        if (item < menu->firstId || item - menu->firstId >= menu->actions.size()) continue;
        MenuAction a = menu->actions[item - menu->firstId];
        if (a.run && (a.isEnabled ? a.isEnabled() : a.enabled)) a.run();
        return;
    }
}

// --- Dock and power --------------------------------------------------------------------------------------
static void sendText(uint16_t type, const std::string& text)
{
    if (!connection()) return;
    auto m = message<luma_text>(type);
    m.length = static_cast<uint32_t>(text.size());
    connection()->send(&m, sizeof(m), text.data(), text.size());
}
void Application::setBadge(std::string text)
{
    if (text.size() > 24) text.resize(24);
    sendText(LUMA_APP_BADGE, text);
}
void Application::setProgress(double value)
{
    sendText(LUMA_APP_BADGE, value < 0 || !(value <= 1) ? "" : base::format("progress:%.2f", value));
}
void Application::keepAwake(bool on)
{
    auto m = message<luma_value>(LUMA_IDLE_INHIBIT);
    m.value = on;
    if (connection()) connection()->send(&m, sizeof(m));
}

}  // namespace mk
