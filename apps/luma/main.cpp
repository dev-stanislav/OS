#include "desktop.h"
#include <pcbridge/link.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <ctime>

namespace luma
{
Session ui;
static bool ending;
static bool mayQuit;
static std::vector<std::pair<int, string>> children;

const base::AppInfo* installedApp(const string& id)
{
    for (const auto& app : ui.installed)
        if (app.id == id) return &app;
    return nullptr;
}
const shell::RunningApp* running(const string& id)
{
    for (const auto& app : shell::apps())
        if (app.id == id) return &app;
    return nullptr;
}
void message(const string& title, const string& body)
{
    showAlert(nullptr, {.title = title, .message = body, .buttons = {"Гаразд"}}, [](int, bool) {});
}
base::LaunchResult dispatch(const string& id, const vector<string>& files)
{
    if (ending) return {false, 0, "Сеанс завершується."};
    const auto* app = installedApp(id);
    if (!app) return {false, 0, "Застосунок недоступний."};
    if (app->singleInstance) {
        if (auto* live = running(id)) {
            if (files.empty()) {
                for (auto& w : shell::windows())
                    if (w.client == live->client && w.minimized()) {
                        shell::windowAction(w.id, LUMA_ACT_RESTORE);
                        break;
                    }
                shell::appAction(live->client, LUMA_APP_ACTIVATE);
                return {true, live->pid, {}};
            }
            if (base::openInRunningApp(id, files)) return {true, live->pid, {}};
        } else {
            for (auto& child : children)
                if (child.second == id && files.empty()) return {true, child.first, {}};
        }
    }
    auto result = base::startApp(*app, files);
    if (result.ok) children.emplace_back(result.pid, id);
    return result;
}
void launch(const string& id, const vector<string>& files)
{
    hidePreviews();
    dismissOverlay();
    auto result = dispatch(id, files);
    if (!result.ok) message(id, result.error);
}
void open(const string& path)
{
    if (base::isDirectory(path)) {
        launch("files", {path});
        return;
    }
    auto result = base::openPath(path);
    if (!result.ok) message("Не вдалося відкрити", result.error);
}
void lock()
{
    cancelScreenshot();
    hidePreviews();
    dismissOverlay();
    if (write(ui.channel, "L", 1) != 1)
        message("Не вдалося заблокувати екран", "Завершіть сеанс і увійдіть знову.");
}
void logout()
{
    cancelScreenshot();
    dismissOverlay();
    if (ending) return;
    ending = true;
    for (auto& a : shell::apps())
        shell::appAction(a.client, LUMA_APP_QUIT);
    startTimer(2200, false, [] {
        if (ending) ending = false;
    });
}
void power(bool restart)
{
    dismissOverlay();
    showAlert(nullptr,
              {.title = restart ? "Перезапустити MiniOS?" : "Вимкнути MiniOS?",
               .message = "Спочатку збережіть відкриті документи.",
               .buttons = {"Скасувати", restart ? "Перезапустити" : "Вимкнути"},
               .cancel = 0},
              [restart](int button, bool) {
                  if (button != 1) return;
#ifdef MINIOS_X11
                  if (write(ui.channel, restart ? "B" : "S", 1) != 1)
                      message("MiniOS", "Сеанс недоступний.");
#else
                  auto response = base::AdminConnection().request(
                      base::Json::object({{"op", "power"}, {"action", restart ? "restart" : "off"}}));
                  if (!response["ok"].asBool()) message("MiniOS", response["error"].asString());
#endif
              });
}
void showAboutSystem()
{
    message("MiniOS  " + string(MINIOS_VERSION),
            "Luma   •   " + base::format("%d × %d", int(ui.screen.w), int(ui.screen.h)) + "\n" +
                base::format("%d застосунків", int(ui.installed.size())) + "   •   " + base::homeDir());
}
static void tick()
{
    for (auto it = children.begin(); it != children.end();) {
        int status = 0;
        if (waitpid(it->first, &status, WNOHANG) != it->first) {
            ++it;
            continue;
        }
        bool stopped = WIFSIGNALED(status) && (WTERMSIG(status) == SIGTERM || WTERMSIG(status) == SIGKILL);
        if (!ending && !stopped && (!WIFEXITED(status) || WEXITSTATUS(status)))
            message("Застосунок завершив роботу", it->second);
        it = children.erase(it);
    }
    if (ending && shell::apps().empty() && children.empty()) {
        stopBridge();
        mayQuit = true;
        ui.desktop->onClose = nullptr;
        Application::get().quit();
    }
}
// The Linux launchers share a renderer but each has its own bundle identity.
// Keep a missing module out of Start, even if its launcher is on disk.
static bool visibleApp(const base::AppInfo& app)
{
    using pcbridge::Endpoint;
    using pcbridge::Helper;
    if (!app.hidden) return app.id != "luma";
    if (!app.system) return false;
#ifdef MINIOS_X11
    if (app.id == "telegramvm" || app.id == "steamvm")
        return access(app.executable.c_str(), X_OK) == 0;
#endif
    if (app.id == "telegramvm") return Endpoint(Helper::Desktop).port;
    if (app.id == "steamvm") return Endpoint(Helper::Steam).port;
    if (app.id == "winevm") return Endpoint(Helper::Wine).port;
    if (app.id == "codexvm") return pcbridge::codexAvailable();
    return false;
}

static void start()
{
    ui.screen = Application::get().screenSize();
    for (auto& app : base::installedApps())
        if (visibleApp(app)) {
            if (app.id == "gallery") app.icon = base::iconPath("apps/studio");
            if (app.id == "hello") app.icon = base::iconPath("apps/users");
            ui.installed.push_back(app);
        }
    auto prefs = std::make_shared<base::Prefs>("desktop");
    ui.wallpaper = prefs->get("wallpaper", "/System/Library/Wallpapers/swell.jpg");
    ui.magnify = prefs->getBool("dock_magnify", true);
    ui.showIcons = prefs->getBool("show_icons", true);
    shell::subscribe();
    makeDesktop();
    makePanel();
    makeDock();
    if (int fd = prefs->watchFd(); fd >= 0)
        watchFd(fd, true, false, [prefs] {
            if (!prefs->reload()) return;
            string file = prefs->get("wallpaper", "/System/Library/Wallpapers/swell.jpg");
            if (file != ui.wallpaper) {
                ui.wallpaper = file;
                ui.reloadWallpaper();
            }
            ui.magnify = prefs->getBool("dock_magnify", true);
            bool show = prefs->getBool("show_icons", true);
            if (show != ui.showIcons) {
                ui.showIcons = show;
                ui.reloadFiles();
            }
            ui.loadPins();
        });
    shell::onIdle = [](int seconds) {
        if (seconds <= 0) return;
        int minutes = base::Prefs("security").getInt("lock_minutes", 0);
        if (minutes > 0 && seconds / 60 == minutes) lock();
    };
    startBridge();
    shell::onSwitcher = switchWindows;
    shell::onWindowsChanged = [] { ui.updateIcons(); };
    shell::onAppsChanged = [] {
        ui.reloadDock();
        ui.shelf->invalidate();
        ui.bar->invalidate();
        ui.updateIcons();
    };
    shell::onMenusChanged = [](uint32_t) { ui.bar->invalidate(); };
    shell::onLayoutChanged = [] { ui.bar->invalidate(); };
    auto startMenu = [](bool down) {
        if (down) toggleStart();
    };
    shell::setHotkey(KEY_LEFTMETA, {}, startMenu);
    shell::setHotkey(KEY_ESC, {.ctrl = true}, startMenu);
    // Restore exactly the windows minimized by Win+M, back to front.
    static vector<uint32_t> batch;
    shell::setHotkey(KEY_M, {.super = true}, [](bool down) {
        if (!down) return;
        vector<uint32_t> visible;
        for (auto& w : shell::windows())
            if (w.kind == LUMA_KIND_NORMAL && !w.minimized() && int(w.workspace) == shell::workspace())
                visible.push_back(w.id);
        if (visible.empty()) return;
        batch = visible;
        for (auto id : batch)
            shell::windowAction(id, LUMA_ACT_MINIMIZE);
    });
    shell::setHotkey(KEY_M, {.shift = true, .super = true}, [](bool down) {
        if (!down) return;
        while (!batch.empty()) {
            for (auto& w : shell::windows())
                if (w.id == batch.back() && w.minimized() && int(w.workspace) == shell::workspace())
                    shell::windowAction(w.id, LUMA_ACT_RESTORE);
            batch.pop_back();
        }
    });
    shell::setHotkey(KEY_SYSRQ, {}, [](bool down) {
        if (down) takeScreenshot(Shot::Screen);
    });
    shell::setHotkey(KEY_SYSRQ, {.alt = true}, [](bool down) {
        if (down) takeScreenshot(Shot::Window);
    });
    shell::setHotkey(KEY_S, {.shift = true, .super = true}, [](bool down) {
        if (down) takeScreenshot(Shot::Area);
    });
    shell::setHotkey("Super+R", [](bool down) {
        if (down) showRun();
    });
    shell::setHotkey(KEY_PAUSE, {.super = true}, [](bool down) {
        if (down) launch("settings", {"settings://system"});
    });
    shell::setHotkey("Super+I", [](bool down) {
        if (down) showSettings();
    });
    shell::setHotkey("Ctrl+Space", [](bool down) {
        if (down) toggleLauncher();
    });
    shell::setHotkey("Super+Space", [](bool down) {
        if (down) toggleLauncher();
    });
    shell::setHotkey("Super+L", [](bool down) {
        if (down) lock();
    });
    shell::setHotkey("Super+E", [](bool down) {
        if (down) launch("files");
    });
    shell::setHotkey(KEY_ESC, {.shift = true, .ctrl = true}, [](bool down) {
        if (down) launch("activity");
    });
    shell::setHotkey("F3", [](bool down) {
        if (down) shell::showOverview(LUMA_OVERVIEW_ALL);
    });
    startTimer(350, true, tick);
    // Only uncover the desktop once its windows have had a chance to commit.
    startTimer(120, false, [] {
        if (write(ui.channel, "R", 1) != 1) _exit(1);
    });
}
}

int main(int argc, char** argv)
{
    using namespace luma;
    const char* channel = getenv("LUMA_SESSION_FD");
    if (!channel || !getenv("LUMA_TOKEN") || getuid() == 0) return 1;
    ui.channel = atoi(channel);
    if (ui.channel < 3 || fcntl(ui.channel, F_SETFD, FD_CLOEXEC) < 0) return 1;
    unsetenv("LUMA_SESSION_FD");
    Application app("luma", argc, argv);
    app.quitWithLastWindow = false;
    app.onLaunch = start;
    app.onQuit = [] { return mayQuit; };
    return app.run();
}
