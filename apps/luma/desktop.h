#pragma once
#include <minikit/minikit.h>
#include <minikit/shell.h>

namespace luma
{
using namespace mk;
using std::string;
using std::vector;
constexpr float panelHeight = 32;
struct Session {
    int channel = -1;
    Size screen;
    Window *desktop = nullptr, *panel = nullptr, *dock = nullptr, *overlay = nullptr;
    View *background = nullptr, *bar = nullptr, *shelf = nullptr;
    vector<base::AppInfo> installed;
    bool magnify = true, showIcons = true;
    string wallpaper;
    std::function<void(const string&, const string&)> makeShortcut;
    std::function<void()> reloadWallpaper, reloadFiles, updateIcons, reloadDock, loadPins;
};
extern Session ui;
void makeDesktop();
void makeDock();
vector<shell::WindowInfo> appWindows(const string& id);
void previewApp(const string& id, float center, bool immediate = false);
void leavePreviews();
void hidePreviews();
bool showingPreviews();
void switchWindows(int action);
void makePanel();
void toggleLauncher();
void toggleStart();
void showRun();
enum class Shot { Screen, Window, Area };
void takeScreenshot(Shot mode);
void cancelScreenshot();
void screenshotToast(const string& file);
void dismissToast();
void runInput(string input);
void showSettings();
vector<string> pinnedApps();
void pinApp(const string& id, bool pin);
void dismissOverlay();
void showControls();
void showCalendar();
void showAboutSystem();
void lock();
void logout();
void power(bool restart);
void startBridge();
void stopBridge();
base::LaunchResult dispatch(const string& id, const vector<string>& files);
void launch(const string& id, const vector<string>& files = {});
void open(const string& path);
void message(const string& title, const string& body);
const base::AppInfo* installedApp(const string& id);
const shell::RunningApp* running(const string& id);
Menu systemMenu();
Menu desktopMenu();
}
