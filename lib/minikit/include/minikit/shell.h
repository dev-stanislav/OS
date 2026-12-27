// Extra powers of trusted components (desktop shell, login and lock screen,
// screenshot tool).  They need the matching right, see <luma/protocol.h>.
#pragma once

#include <luma/protocol.h>
#include <minikit/window.h>

namespace mk::shell {

// Windows with a fixed place.  Set the kind before show().
Window* createSurface(luma_kind kind, Rect frame, std::string title = "");
void moveSurface(Window* w, Rect frame);
struct Material { Rect rect; float radius; luma_material_kind kind; };
void setMaterials(Window* w, std::vector<Material> materials);
void setInputRegion(Window* w, std::vector<Rect> rects);        // empty = everything
void reserveEdge(Window* w, int edge /* LUMA_EDGE_* */, float size);

struct WindowInfo {
    uint32_t id = 0, client = 0;
    int pid = 0;
    std::string title;
    luma_kind kind = LUMA_KIND_NORMAL;
    uint32_t state = 0, workspace = 0, order = 0;
    Rect frame;
    bool minimized() const { return state & LUMA_STATE_MINIMIZED; }
    bool focused() const { return state & LUMA_STATE_FOCUSED; }
};
struct RunningApp {
    uint32_t client = 0;
    int pid = 0;
    std::string id, name, badge;
    bool active = false, responding = true;
};
// Live lists, kept up to date after subscribe().
void subscribe();
const std::vector<WindowInfo>& windows();               // top first
const std::vector<RunningApp>& apps();
const RunningApp* activeApp();
extern std::function<void()> onWindowsChanged, onAppsChanged;

void windowAction(uint32_t window, luma_shell_window_action action, uint32_t value = 0);
void appAction(uint32_t client, luma_shell_app_action action);
void setIconRect(uint32_t window, Rect onScreen);       // minimise animation target

// The menu bar of an application.
std::vector<MenuItem> appMenus(uint32_t client);        // action = send to the app
void appMenuOpening(uint32_t client);
extern std::function<void(uint32_t client)> onMenusChanged;

// Global keys.
void setHotkey(Shortcut s, std::function<void(bool down)> fn);
void setHotkey(int code, Mods mods, std::function<void(bool down)> fn);
uint32_t switcherWindow();                               // global id of the selection
extern std::function<void(int action)> onSwitcher;      // struct luma_switcher

int workspace();
int workspaceCount();
void setWorkspace(int index, int count = 0);            // 0 = keep the count
extern std::function<void()> onWorkspaceChanged;
void showOverview(luma_overview mode);

std::vector<std::string> keyboardLayouts();
int keyboardLayout();
void setKeyboardLayout(int index);
extern std::function<void()> onLayoutChanged;

extern std::function<void(int idleSeconds)> onIdle;
void setLocked(bool locked);
// Null image on failure.  window 0 = the screen; an empty rect = everything.
void capture(uint32_t window, Rect rect, bool cursor, std::function<void(Image)> done);

}  // namespace mk::shell
