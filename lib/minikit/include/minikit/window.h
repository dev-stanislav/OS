// Application, windows, menus, dialogs, clipboard, timers.
#pragma once

#include <base/apps.h>
#include <base/files.h>
#include <base/prefs.h>
#include <base/strings.h>
#include <base/system.h>
#include <minikit/lists.h>

namespace mk {

// --- Menus ---------------------------------------------------------------------
struct MenuItem {
    std::string title;
    std::function<void()> action;
    Shortcut shortcut;
    Icon icon;
    std::vector<MenuItem> submenu;
    bool separator = false;
    bool enabled = true, checked = false;
    // Evaluated when a menu opens and before a shortcut runs.
    std::function<bool()> isEnabled, isChecked;

    MenuItem() = default;
    MenuItem(std::string title, std::function<void()> action, Shortcut shortcut = {}, Icon icon = {});
    MenuItem(std::string title, std::vector<MenuItem> submenu);
    MenuItem& enableIf(std::function<bool()> f) { isEnabled = std::move(f); return *this; }
    MenuItem& checkIf(std::function<bool()> f) { isChecked = std::move(f); return *this; }
    static MenuItem line() { MenuItem m; m.separator = true; return m; }
};
class Menu {
public:
    Menu() = default;
    Menu(std::vector<MenuItem> items) : items(std::move(items)) {}
    std::vector<MenuItem> items;
    bool empty() const { return items.empty(); }
    // Opens at a point of the view; runs the chosen action.
    void popup(View* view, Point at, std::function<void()> closed = {}) const;
    // Opens below (or above) a rectangle of the view, at least `minWidth` wide.
    void popupBelow(View* view, Rect anchor, float minWidth = 0, std::function<void()> closed = {}) const;
};
// Menus with the usual actions for the focused text view.
std::vector<MenuItem> standardEditItems();              // undo ... select all

// --- Windows ----------------------------------------------------------------------
enum class WindowStyle {
    Standard,           // title bar with window buttons
    Unified,            // toolbar and title share one bar (setToolbar)
    FullContent,        // buttons float over the content; content draws its own top
    Dialog,             // close button only
    Borderless
};
struct WindowOptions {
    std::string title;
    Size size{800, 560};        // with the title bar; 0 = as the content needs
    Size minSize{320, 200};
    WindowStyle style = WindowStyle::Standard;
    bool resizable = true;
    std::string autosave;       // remembers size and position under this name
};
class Window {
public:
    explicit Window(WindowOptions options);
    virtual ~Window();
    // Windows are created with `new` or make_unique and live until closed:
    // close() destroys the object after the current event.
    static Window* create(WindowOptions options) { return new Window(std::move(options)); }

    View* content() const;                              // container below the title bar
    template <class T, class... Args>
    T* setContent(Args&&... args)
    {
        auto v = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = v.get();
        setContentView(std::move(v));
        return raw;
    }
    void setContentView(std::unique_ptr<View> view);
    // Views at the left, centre and right of the title bar (Unified style).
    Stack* toolbarLeft();
    Stack* toolbarCenter();
    Stack* toolbarRight();
    // Extend the sidebar material: width of the translucent area at the left.
    void setSidebarWidth(float width);

    void setTitle(std::string title);
    const std::string& title() const;
    void setSubtitle(std::string subtitle);
    void setModified(bool modified);                    // dot in the close button
    void show();
    void close();                                       // asks onClose first
    void destroy();                                     // without asking
    void minimize();
    void toggleZoom();
    void toggleFullscreen();
    void activate();                                    // bring to front with focus
    bool isActive() const;
    bool isFullscreen() const;
    bool isVisible() const;
    Size size() const;
    void resize(Size size);
    void center();
    float scale() const;                                // pixels per logical unit
    std::function<bool()> onClose;                      // false = stay open
    std::function<void()> onClosed;                     // just before destruction
    std::function<void()> onActivate, onDeactivate;
    std::function<void()> onResize;
    std::function<bool(const KeyEvent&)> onKey;         // unhandled keys
    void addShortcut(Shortcut s, std::function<void()> action);

    // Buttons pressed by Enter and Escape (when the focused view ignores them).
    void setDefaultButton(Button* button);
    void setCancelButton(Button* button);
    // A modal dialog attached to this window.
    void presentSheet(Window* dialog);
    View* focusedView() const;
    void setFocus(View* view);
    void setCursor(Cursor c);
    Image snapshot();                                   // for tests and thumbnails

    struct Private;
    Private* d;                                         // implementation, shell.h
};

// A panel pointing at a view; closes when the user clicks elsewhere.
class Popover {
public:
    static Window* show(View* anchor, std::unique_ptr<View> content, Size size = {},
                        std::function<void()> closed = {});
};

// --- Dialogs: asynchronous, the callback gets the result --------------------------------
struct AlertOptions {
    std::string title, message;
    std::vector<std::string> buttons;                   // last = default action
    enum Kind { Info, Warning, Error, Question } kind = Info;
    int cancel = -1;                                    // button index for Escape
    bool destructive = false;                           // default button in red
    std::string checkbox;                               // optional "Do not ask again"
};
void showAlert(Window* parent, AlertOptions options,
               std::function<void(int button, bool checked)> done = {});
void showError(Window* parent, std::string title, std::string message);
void askText(Window* parent, std::string title, std::string message, std::string initial,
             std::function<void(bool ok, const std::string& text)> done, bool secure = false);
struct FileDialogOptions {
    std::string title, directory, name;                 // name: suggestion when saving
    std::vector<std::string> extensions;                // empty = all files
    bool save = false, folders = false, multiple = false;
};
// Empty result = cancelled.  Saving over an existing file asks first.
void showFileDialog(Window* parent, FileDialogOptions options,
                    std::function<void(const std::vector<std::string>& paths)> done);
void showColorPicker(Window* parent, Color initial, std::function<void(Color)> changed);
// Asks for an administrator password and keeps `connection` authorised.
void authorize(Window* parent, std::string reason, std::shared_ptr<base::AdminConnection> connection,
               std::function<void(bool ok)> done);
void showAbout(Window* parent);                         // from app.json

// --- Clipboard --------------------------------------------------------------------------------
namespace clipboard {
void set(DataBundle data);
void setText(std::string text);
bool has(const char* mime);                             // current formats
void get(const char* mime, std::function<void(std::string data)> done);     // "" = none
void getText(std::function<void(std::string text)> done);
extern std::function<void()> onChange;
}  // namespace clipboard

// --- Time and threads ----------------------------------------------------------------------------
// Everything in MiniKit belongs to the main thread; only post() may be called
// from others.
int startTimer(int ms, bool repeat, std::function<void()> fn);          // returns an id
void stopTimer(int id);
void post(std::function<void()> fn);                    // run soon on the main thread
// work() on a worker thread, then done() on the main thread.
void runAsync(std::function<void()> work, std::function<void()> done = {});
int watchFd(int fd, bool read, bool write, std::function<void()> fn);   // returns an id
void unwatchFd(int id);
// Calls fn (rate limited) when something in the directory or file changed.
class FileWatch {
public:
    FileWatch(const std::string& path, std::function<void()> fn);
    ~FileWatch();
private:
    int fd_, id_;
};

// --- Application -------------------------------------------------------------------------------------
class Application {
public:
    // Connects to the window server; exits with a message when there is none.
    // `id` is the bundle name.
    Application(const char* id, int argc, char** argv);
    ~Application();
    static Application& get();
    const std::string& id() const;
    const base::AppInfo& info() const;                  // from the bundle
    std::string resource(const std::string& name) const;        // file in the bundle

    // Menus between the application menu (About, Settings..., Hide, Quit; made
    // automatically) and Window/Help.
    void setMenus(std::vector<MenuItem> menus);
    void updateMenus();                                 // titles or items changed
    std::function<void()> onSettings;                   // enables "Settings..."
    std::function<void()> onHelp;

    // Files from the command line, from "Open with" and from drops on the dock.
    std::function<void(const std::vector<std::string>& files)> onOpen;
    std::function<void()> onActivate;                   // started again while running
    std::function<bool()> onQuit;                       // false = cancel
    bool quitWithLastWindow = true;
    void setBadge(std::string text);                    // on the dock icon
    void setProgress(double value);                     // 0..1, negative = none
    void keepAwake(bool on);

    // run() calls onOpen(files) or, without files, onLaunch(); then processes
    // events until quit().
    std::function<void()> onLaunch;
    int run();
    void quit();                                        // asks onQuit and windows
    std::vector<Window*> windows() const;
    Window* activeWindow() const;
    Size screenSize() const;                            // logical units
    Rect workArea() const;

    struct Private;
    Private* d;
};

}  // namespace mk
