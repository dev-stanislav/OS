// Windows and the application behind the public interface.  Private to MiniKit.
#pragma once

#include <minikit/window.h>

#include "../core/host.h"
#include "connection.h"

namespace mk {

class WindowFrame;
class TitleBar;
class Button;

struct Buffer {
    uint32_t id = 0;
    SharedMemory memory;
    gfx_surface surface = {};
    bool busy = false;                      // the server reads it
    gfx_region stale = {};                  // changes since it was drawn
};

struct Window::Private : WindowPrivate {
    Private(Window* window, WindowOptions options);
    ~Private() override;

    WindowOptions options;
    std::string subtitle;
    bool modified = false;
    luma_kind kind = LUMA_KIND_NORMAL;
    uint32_t id, flags = 0, state = 0;
    float radius = 0;                       // of the corners, logical
    bool shown = false, closing = false;
    bool appHidden = false;                 // by "Hide" in the application menu

    // --- View structure ---------------------------------------------------------
    WindowFrame* frame = nullptr;           // the root
    View* contentHost = nullptr;
    TitleBar* titleBar = nullptr;
    float sidebarWidth = 0;
    float barHeight() const;                // title bar or toolbar, 0 = none
    bool translucentSidebar() const;
    bool glassToolbar() const;
    bool solid = false;                     // drawing a snapshot: no materials behind it
    void updateMaterials();
    std::vector<luma_material> customMaterials;     // shell.h
    bool drawsBackground = true;
    Size naturalSize();

    // --- Server state ---------------------------------------------------------------
    bool created = false, configured = false;
    uint32_t serial = 0, committedSerial = 0;
    gfx_rect screenRect = {0, 0, 0, 0};
    gfx_rect wantedPosition = {LUMA_AUTO, LUMA_AUTO, 0, 0};
    bool connected() const;                 // false: headless
    void create();
    void sendLimits();
    void setState(uint32_t set, uint32_t clear);
    void configure(const luma_configure& c);
    void applyState(uint32_t newState);
    void scaleChanged(float before);

    // --- Drawing ------------------------------------------------------------------------
    std::vector<std::unique_ptr<Buffer>> buffers;
    Buffer* front = nullptr;                // committed last
    bool framePending = false;
    bool opaque() const;
    int drawFrame();                        // returns ms until it wants to run again, -1 = events
    void renderInto(gfx_surface* target, const gfx_region& region);
    Buffer* freeBuffer();
    void releaseBuffers();
    void bufferReleased(uint32_t buffer);
    int paintedPixels = 0;                  // of the last frame, for tests

    // --- Relations --------------------------------------------------------------------------
    Private* parent = nullptr;
    std::vector<Private*> children;         // popups, dialogs
    void setParent(Private* p);
    luma_rect anchor = {};
    luma_side side = LUMA_BELOW;
    std::function<void()> dismissed;        // popups: closed by the user or the server
    bool popup() const { return kind == LUMA_KIND_POPUP || kind == LUMA_KIND_TOOLTIP; }
    void finishClose();

    // --- Input ----------------------------------------------------------------------------------
    std::vector<std::pair<Shortcut, std::function<void()>>> shortcuts;
    ViewRef defaultButton, cancelButton;    // Button
    bool escapeCloses = false;
    void pointerEvent(const luma_pointer& e);
    void scrollEvent(const luma_scroll& e);
    void keyEvent(const luma_key& e);
    bool handleKey(const KeyEvent& e);
    void startMove(uint32_t edges);
    Cursor shownCursor = Cursor::Arrow, override = Cursor::Arrow;
    bool hasOverride = false;
    void updateCursor();
    void hoverChanged() override;
    void forget(View* subtree) override;
    ViewRef tooltipFor;
    int tooltipTimer = 0;
    Private* tooltipWindow = nullptr;
    void showTooltip();
    void hideTooltip();

    void saveGeometry();
    void loadGeometry();
};

inline Window::Private* privateOf(const Window* w) { return w ? w->d : nullptr; }

// Every living window, oldest first; also without an Application.
std::vector<Window*>& allWindows();

// inspect.cpp: describes the interface to tests and assistive programs.
void startInspector();
void stopInspector();
std::string describeWindow(const Window& window);       // JSON
Window::Private* findWindow(uint32_t id);

// Opens a borderless window at an anchor (window coordinates of the parent).
Window* openPopup(Window* parent, Rect anchor, luma_side side, Size size, luma_kind kind,
                  uint32_t flags, float radius, std::unique_ptr<View> content,
                  std::function<void()> dismissed);
Rect headlessPlacement(Rect anchor, Size size, luma_side side, Size screen);

// --- Menus --------------------------------------------------------------------------------------
namespace menus {
bool active();
bool pointer(Window::Private* window, const luma_pointer& e);   // true = taken
bool scroll(Window::Private* window, const luma_scroll& e);
bool key(const KeyEvent& e);
void closeAll();
void windowGone(Window::Private* window);
void refresh(std::vector<MenuItem>& items);         // evaluates isEnabled, isChecked
MenuItem* findShortcut(std::vector<MenuItem>& items, const KeyEvent& e);
}  // namespace menus

// --- Application ----------------------------------------------------------------------------------
struct DragSession {
    ViewRef source;
    std::function<void(int)> done;
    SharedMemory memory, icon;
    uint32_t iconBuffer = 0;
    bool active = false;
    DataBundle data;                        // headless tests
};

struct Application::Private {
    explicit Private(Application* app) : app(app) {}
    Application* app;
    std::string id;
    base::AppInfo info;
    std::vector<std::string> files;         // from the command line
    Connection connection;
    bool welcomed = false, quitting = false;
    luma_screen screen = {};
    uint32_t nextId = 1;                    // windows and buffers
    uint32_t lastPointerSerial = 0;

    void connect();
    void handle(const luma_header* m, size_t size, int fd);
    void screenChanged(const luma_screen& s);
    int beforeWait();
    void lost(const char* reason);
    int themeWatch = 0, themeTimer = 0;
    void watchTheme();
    void themeMayHaveChanged();
    std::vector<Window::Private*> focusHistory;     // newest last
    uint32_t quitWaitsFor = 0;              // window that asks its user a question
    void windowClosed();
    void hide();
    void unhide();

    // The menu bar
    std::vector<MenuItem> userMenus, menuBar;
    struct MenuAction {
        std::function<void()> run;
        std::function<bool()> isEnabled;
        bool enabled;
    };
    // Of the menu bar that was sent last and of the one before it, which the
    // shell may still show.  Ids are never reused at once.
    struct SentMenu {
        uint32_t firstId = 1;
        std::vector<MenuAction> actions;
        std::string text;
    } sentMenu, olderMenu;
    bool menuDirty = true;
    void buildMenuBar();
    void sendMenuBar(bool force);
    void menuAction(uint32_t item);

    // Clipboard, drag and drop
    DataBundle clipboardFormats, clipboardOwn;
    bool clipboardOwned = false;
    struct ClipboardWait {
        std::string mime;
        std::function<void(std::string)> done;
    };
    std::vector<ClipboardWait> clipboardWaits;
    DragSession drag;
    DataBundle dragData;                    // of the drag over our windows
    bool (*shellMessage)(const luma_header* m, size_t size, int fd) = nullptr;      // shell.cpp
};
Application::Private* appPrivate();                 // null without an Application
Connection* connection();                           // null when headless

Size screenSizeLogical();
std::string serializeMenus(std::vector<MenuItem>& items, uint32_t firstId,
                           std::vector<Application::Private::MenuAction>* actions);

}  // namespace mk
