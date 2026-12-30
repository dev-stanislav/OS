// The Luma window server: one object, one poll loop.  The members are grouped
// by the source file that implements them.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <luma/protocol.h>

#include "blit.h"
#include "design.h"
#include "util.h"

namespace base {
class Prefs;
}

namespace ws {

struct Server;
struct Client;
struct Window;
class Compositor;
class Backend;
class Control;

struct Options {
    bool headless = false;
    int width = 1280, height = 800;
    std::string socketPath, tokensPath, controlPath;
    bool manualClock = false;           // time only moves through advanceClock()
};

// --- Limits for untrusted clients -----------------------------------------------
constexpr size_t kMaxClients = 256;
constexpr size_t kMaxWindows = 256;             // per client
constexpr size_t kMaxBuffers = 1024;            // per client
constexpr size_t kMaxClientBytes = 768u << 20;  // mapped pixels per client
constexpr int kMaxBufferSide = 16384;
constexpr size_t kMaxOutMessages = 2048;        // queued events per client
constexpr size_t kMaxOutBytes = 2u << 20;
constexpr int kMaxReadsPerRound = 64;           // fairness between clients
constexpr size_t kMaxClipboard = 64u << 20;
constexpr size_t kMaxMenuBytes = LUMA_MAX_MESSAGE - sizeof(luma_text);
constexpr size_t kMaxHotkeys = 256;

// --- shm.cpp: shared memory that cannot hurt us -----------------------------------
struct Mapping {
    void* addr = nullptr;
    size_t size = 0;
    int slot = -1;
};
// Maps `size` bytes read-only after checking the object really has them.  If
// the client truncates it later, the fault handler puts zero pages there and
// mappingFaulted() reports it.
bool mapShared(int fd, size_t size, Mapping* out);
void unmapShared(Mapping& m);
bool mappingFaulted(const Mapping& m);
bool anyMappingFaulted();
void installFaultHandler();
int createShm(const char* name, size_t size);           // read-write, ours
bool readFully(int fd, void* out, size_t size, size_t offset);

// --- Objects ---------------------------------------------------------------------
struct Buffer {
    uint32_t id = 0;
    int w = 0, h = 0, stride = 0;       // stride in pixels
    bool opaque = false;
    Mapping map;
    Window* window = nullptr;           // where it is shown
    const uint32_t* px() const { return (const uint32_t*)map.addr; }
    Image image() const { return Image{px(), w, h, stride, opaque}; }
};

struct Material {
    Rect rect;                          // window coordinates
    int radius = 0;
    uint32_t kind = 0;
};
// Blurred backdrop of one material rectangle, kept between frames.
struct MaterialCache {
    Rect rect;                          // on screen, clipped
    Rect shape;                         // original outline on screen for the refracting edge
    int radius = 0;                     // radius of shape, not rect
    uint32_t kind = 0;
    int factor = 0, box = 0;
    int sw = 0, sh = 0;
    std::vector<uint32_t> small, smallBlur;     // reduced backdrop, before and after blur
    Surface blurred{};                  // full size, tinted, ready to copy
    Region dirty;                       // screen coordinates: backdrop changed here
    bool valid = false;
};

struct Present {                        // what the compositor shows for a window
    RectF r;
    float opacity = 1;
};

enum class Snap : uint8_t { None, Left, Right, TopLeft, TopRight, BottomLeft, BottomRight, Zoom };

struct Window {
    Client* client = nullptr;
    uint32_t id = 0, gid = 0;           // client's id, global id
    uint32_t kind = LUMA_KIND_NORMAL, flags = 0;
    Window* parent = nullptr;
    std::vector<Window*> children;
    std::string title;

    Rect rect;                          // frame on screen (logical: without animation)
    Rect restore;                       // frame to return to from zoom, snap, full screen
    bool hasRestore = false;
    bool placed = false;                // position was chosen
    bool userPlaced = false;            // by the client, not the cascade
    int minW = 0, minH = 0, maxW = 0, maxH = 0;
    int radius = 0;
    Rect anchor;
    uint32_t side = LUMA_BELOW;
    uint32_t state = 0;                 // MINIMIZED ZOOMED FULLSCREEN SNAPPED
    Snap snap = Snap::None;
    uint32_t workspace = 0;
    bool mapped = false;                // has content and is not hidden by its client
    bool dismissed = false;             // popup after LUMA_POPUP_DONE
    Buffer* buffer = nullptr;
    std::vector<Material> materials;
    std::vector<Rect> inputRects;
    uint32_t cursor = LUMA_CURSOR_ARROW;

    // Configure handshake.
    uint32_t cfgSerial = 0;             // newest sent
    uint32_t sizeSerial = 0;            // newest sent that changed the size
    uint32_t ackSerial = 0;             // newest the client committed for
    Rect cfgRect;                       // rectangle of the newest configure
    uint32_t cfgState = ~0u, cfgWorkspace = ~0u;
    bool cfgPending = false;            // throttled: send when acknowledged
    Nanos cfgSentAt = 0;
    uint32_t resizeEdges = 0;           // interactive resize in progress
    bool frameWanted = false;

    // Presentation: animates from `animFrom` to the current target.
    Present animFrom;
    Nanos animStart = 0, animDur = 0;
    Curve animCurve = Curve::Standard;
    bool animArc = false;               // minimise: the centre sinks on an arc
    Nanos movedAt = 0;                  // materials are opaque while it moves
    Nanos flashStart = 0;
    Rect iconRect;
    bool hasIconRect = false;
    bool visible = false;               // on screen at least partly (LUMA_STATE_VISIBLE)
    bool everShown = false;

    std::vector<MaterialCache> caches;  // compositor
    bool infoDirty = false, infoSent = false;   // shell
    uint32_t infoOrder = ~0u;
    bool hiddenWithApp = false;         // minimised by LUMA_APP_HIDE
};

struct OutMessage {
    std::vector<uint8_t> data;
    int fd = -1;
};
struct Cursors;
struct Hotkey {
    Client* client;
    uint32_t id, code, mods;
    bool held = false;
};

struct Client {
    int fd = -1;
    uint32_t id = 0, rights = 0;
    int pid = 0;
    uint32_t uid = 0;
    bool hello = false, dead = false, subscribed = false;
    std::string appId, appName, badge, menu;
    std::map<uint32_t, std::unique_ptr<Window>> windows;
    std::map<uint32_t, std::unique_ptr<Buffer>> buffers;
    size_t mappedBytes = 0;
    std::vector<OutMessage> out;
    size_t outHead = 0, outBytes = 0;
    bool responding = true, pingOut = false;
    Nanos pingSent = 0, lastHeard = 0;
    bool idleInhibit = false;
    bool appInfoDirty = false, appInfoSent = false;
    bool isApp() const { return hello && !(rights & LUMA_RIGHT_SHELL); }
};

// Clipboard or drag payload, copied out of the client's memory at once, so the
// source can neither change nor withdraw it afterwards.
struct DataObject {
    std::vector<uint8_t> bytes;
    std::vector<luma_format> formats;   // offsets into `bytes`
    void reset() { bytes.clear(), formats.clear(); }
};

struct Ghost {                          // picture of a window that is closing
    uint64_t key = 0;
    Surface image{};
    Present from, to;
    Nanos start = 0, dur = 0;
    Curve curve = Curve::Accelerate;
    int radius = 0, layer = 0;
    uint8_t shadow = 0;
    uint32_t workspace = 0;
    bool sticky = false;
};

struct Settings {
    int quality = 1;                    // 0 performance, 1 balanced, 2 high
    bool reduceTransparency = false, reduceMotion = false, highContrast = false;
    bool dark = false;
    int repeatDelay = 400, repeatRate = 30, doubleClickMs = 400;
    double pointerSpeed = 1.0, scrollSpeed = 3.0;
    bool naturalScroll = false, leftHanded = false;
    std::string cursorTheme = "Luma", switchKey = "alt_shift";
    std::vector<std::string> layouts{"us", "ua"};
    int workspaces = 3;
    bool snap = true, minimizeAnimation = true;
    int displayW = 0, displayH = 0, blankMinutes = 10;
    double scale = 1.0;
};

// --- keymap.cpp -----------------------------------------------------------------
struct KeyMapping {
    uint32_t sym = 0, base = 0;
    char text[8] = {0};
};
int layoutCount();                              // built-in tables
const char* layoutId(int index);                // "us", "ua"
int layoutByName(const std::string& id);        // -1 unknown
// mods: LUMA_MOD_*; caps = Caps Lock is on.
KeyMapping translateKey(int layout, uint32_t code, uint32_t mods, bool caps);
int keyCodeByName(const std::string& name);     // "a", "enter", "f5", "leftshift"; -1
// Key and shift state that types `cp` in the layout; false when it has none.
bool keyForChar(int layout, uint32_t cp, uint32_t* code, bool* shift, bool* altgr);

// --- Scene ----------------------------------------------------------------------
struct Node {
    enum Kind : uint8_t { Content, Solid };
    uint64_t key = 0;
    uint64_t source = 0;                // global id of the window whose pixels these are
    Kind kind = Content;
    Rect frame;                         // where it is drawn
    int natW = 0, natH = 0;             // size the content was made for
    uint8_t alpha = 255;
    uint8_t shadow = 0;                 // design::Shadow
    uint8_t flash = 0;                  // white veil
    uint8_t corners = 15;               // rounded corners: 1 TL, 2 TR, 4 BL, 8 BR
    bool outline = false;               // one-pixel line outside the edge
    bool flat = false;                  // materials as opaque colours
    int radius = 0;
    uint32_t color = 0, border = 0;     // Solid: fill and 1 px inner line, 0xAARRGGBB
    Rect clip;                          // empty = none
    Window* win = nullptr;              // materials, frame callbacks
    Image img;                          // Content pixels
    Rect bounds;                        // frame plus shadow, filled by the compositor
    bool sameLook(const Node& o) const;
};
constexpr uint64_t kKeyGhost = 1ull << 32, kKeySpecial = 2ull << 32;

struct Overview {
    struct Slot {
        Window* win;
        Rect rect;
    };
    std::vector<Slot> slots;
    std::vector<Rect> spaces;           // thumbnails of the workspaces
    Window* hover = nullptr;
    int hoverSpace = -1;
    Window* pressed = nullptr;          // window under the press
    int pressedSpace = -1;
    bool pressedNothing = false;
    bool dragging = false;
    int pressX = 0, pressY = 0;
    Nanos shownAt = 0, hiddenAt = 0;
};

struct CursorImage {
    Surface image{};
    int hotX = 0, hotY = 0;
};
struct Cursors {                        // cursor.cpp
    std::vector<CursorImage> shapes[LUMA_CURSOR_COUNT];        // animation frames
    int frameMs = 70;
    ~Cursors();
};

struct Server {
    explicit Server(const Options& options);
    ~Server();
    Options options;

    // --- server.cpp: life cycle, loop, clock, settings ---
    bool start(std::string* error);
    int run();
    void iterate(int timeoutMs);        // one round of the loop
    bool quitRequested = false;
    Nanos now() const { return options.manualClock ? manualNow : monotonicNow(); }
    Nanos manualNow = 1000 * kMs;
    void advanceClock(Nanos by);        // manual clock: runs timers and frames on the way
    void runTimers();
    Nanos nextDeadline() const;         // 0 = none
    void scheduleFrame() { frameNeeded = true; }
    bool frameNeeded = false;
    Nanos lastFrame = 0;
    bool busy() const;                  // damage, animations or handshakes pending
    void writeTokens();
    uint8_t tokens[3][16]{};
    static constexpr uint32_t kTokenRights[3] = {LUMA_RIGHT_SHELL | LUMA_RIGHT_LOCK,
                                                 LUMA_RIGHT_SHELL | LUMA_RIGHT_CAPTURE,
                                                 LUMA_RIGHT_CAPTURE};
    Settings settings;
    std::unique_ptr<base::Prefs> prefAppearance, prefInput, prefDisplay, prefDesktop;
    std::string prefsHome;              // "" = our own
    void openPrefs(const std::string& home);
    void loadSettings(bool first);
    void applyMode();                   // display preferences -> backend
    void screenChanged();               // new size or work area: tell clients, fix windows
    std::unique_ptr<Backend> backend;
    std::unique_ptr<Compositor> compositor;
    std::unique_ptr<Control> control;
    Rect screen;
    int listenFd = -1;

    // --- connection.cpp: sockets and protocol decoding ---
    std::vector<std::unique_ptr<Client>> clients;
    uint32_t nextClientId = 1, nextWindowGid = 1;
    Client* adoptClient(int fd);
    void acceptClients();
    void readClient(Client* c);
    void flushClient(Client* c);
    void send(Client* c, const void* msg, size_t size, int fd = -1);
    template <class T> void sendMsg(Client* c, T& m, uint16_t type, uint32_t window, int fd = -1)
    {
        m.h.type = type;
        m.h.reserved = 0;
        m.h.window = window;
        send(c, &m, sizeof(m), fd);
    }
    void sendValue(Client* c, uint16_t type, uint32_t window, uint32_t value);
    void fail(Client* c, uint16_t request, int code, const char* text);
    void dropClient(Client* c);         // marks; reapClients() frees
    void reapClients();
    void dispatch(Client* c, const uint8_t* data, size_t size, int fd);
    Client* clientById(uint32_t id);
    Window* windowByGid(uint32_t gid);

    // --- requests.cpp: one handler per request ---
    void onHello(Client* c, const luma_hello& m);
    void onWindowCreate(Client* c, const luma_window_create& m);
    void onWindowDestroy(Client* c, Window* w);
    void onWindowLimits(Client* c, Window* w, const luma_window_limits& m);
    void onWindowState(Client* c, Window* w, const luma_window_state& m);
    void onWindowGeometry(Client* c, Window* w, const luma_window_geometry& m);
    void onWindowDrag(Client* c, Window* w, const luma_window_drag& m);
    void onWindowMaterials(Client* c, Window* w, const luma_window_materials& m, size_t size);
    void onWindowInput(Client* c, Window* w, const luma_window_input& m, size_t size);
    void onBufferCreate(Client* c, const luma_buffer_create& m, int fd);
    void onBufferDestroy(Client* c, const luma_buffer& m);
    void onCommit(Client* c, Window* w, const luma_commit& m, size_t size);
    void releaseBuffer(Client* c, Buffer* b);   // detach everywhere, tell the client
    void destroyBuffer(Client* c, Buffer* b);

    // --- wm.cpp: windows, stacking, focus, states ---
    std::vector<Window*> stack;         // every window, bottom to top
    Window* focus = nullptr;
    Client* activeClient = nullptr;
    uint32_t workspace = 0, workspaceCount = 3;
    int workspaceDir = 0;               // direction of the running switch animation
    Nanos workspaceAnimStart = 0;
    uint32_t workspaceFrom = 0;
    bool showDesktop = false;
    std::vector<std::unique_ptr<Ghost>> ghosts;
    uint64_t nextGhost = 1;
    struct Reserve { Window* win; uint32_t edge; int size; };
    std::vector<Reserve> reserves;
    Rect workArea;
    int cascade = 0;

    int layerOf(const Window* w) const;
    Window* rootOf(Window* w) const;
    std::vector<Window*> ordered() const;       // visible stacking, bottom to top
    bool isShown(const Window* w) const;        // mapped, this workspace, not minimised, lock
    bool isManaged(const Window* w) const;      // kinds the user moves around
    bool focusable(const Window* w) const;
    void mapWindow(Window* w);
    void unmapWindow(Window* w, bool animate);
    void removeWindow(Window* w);               // on destroy: every reference
    void raise(Window* w);
    void setFocus(Window* w);
    void focusBest();                           // after the key window went away
    void activate(Window* w);                   // raise + focus, leaves minimised state
    Window* modalChild(Window* w) const;        // dialog blocking w, or null
    void place(Window* w);
    void placePopup(Window* w);
    Rect constrainSize(const Window* w, Rect r) const;
    void keepReachable(Window* w);
    void setRect(Window* w, const Rect& r, bool animate);
    void sendConfigure(Window* w, bool force = false);
    uint32_t stateBits(const Window* w) const;
    void setMinimized(Window* w, bool on);
    void setZoomed(Window* w, bool on);
    void setFullscreen(Window* w, bool on);
    void setSnap(Window* w, Snap s);
    Rect snapRect(const Window* w, Snap s) const;
    void unsnapKeeping(Window* w);              // leaves zoom/snap, back to `restore` size
    void setWorkspace(uint32_t index, bool animate = true);
    void moveToWorkspace(Window* w, uint32_t index);
    void updateWorkArea();
    void closeRequest(Window* w);
    void dismissPopups(Window* keep = nullptr); // every popup that is not `keep` or its ancestor
    void dismissPopup(Window* w);
    Window* topPopup() const;
    void animate(Window* w, const Present& from, int ms, Curve curve);
    Present target(const Window* w) const;      // where the window belongs right now
    Present presentation(const Window* w, Nanos t) const;
    bool animating(const Window* w, Nanos t) const;
    void makeGhost(Window* w);
    void flash(Window* w);
    int motionMs(int ms) const;
    void buildScene(std::vector<Node>& out, Nanos t);
    bool sceneAnimating(Nanos t) const;
    void updateVisibility(const std::vector<Node>& scene);
    void afterFrame(Nanos t);                   // frame callbacks
    Rect snapPreview;                           // target shown while dragging to an edge
    Nanos snapPreviewAt = 0;
    Rect snapPreviewFrom;
    Nanos themeFadeStart = 0;
    Surface themeFade{};

    // --- input.cpp ---
    double pointerX = 0, pointerY = 0;
    int px = 0, py = 0;                 // rounded pointer position
    uint32_t buttons = 0, mods = 0;
    bool capsLock = false;
    std::array<uint8_t, 256> keyDown{};
    Window* hover = nullptr;            // window that has the pointer
    Window* grab = nullptr;             // implicit grab while a button is down
    uint32_t pointerSerial = 0, lastPressSerial = 0;
    Client* lastPressClient = nullptr;
    Nanos lastClickAt = 0;
    int lastClickX = 0, lastClickY = 0, clickCount = 0;
    uint32_t lastClickButton = 0;
    uint32_t repeatCode = 0;
    Nanos repeatAt = 0;
    int layout = 0;                     // index into activeLayouts
    std::vector<int> activeLayouts;
    bool layoutArmed = false;
    bool superTap = false;
    Nanos lastInput = 0;
    uint32_t idleReported = 0;
    bool blanked = false;
    uint32_t shownCursor = LUMA_CURSOR_COUNT;   // nothing applied yet
    std::unique_ptr<Cursors> cursors;
    int cursorFrame = 0;
    Nanos cursorFrameAt = 0;            // next step of an animated pointer
    void loadCursors();
    void applyCursor();
    std::array<uint8_t, 256> keyEaten{};        // press was consumed: swallow the release
    Nanos settleAt = 0;                 // redraw when a moved window has come to rest
    uint32_t edgeHover = 0;             // resize border under the pointer
    struct Interaction {
        enum Mode { None, Move, Resize } mode = None;
        Window* win = nullptr;
        int startX = 0, startY = 0;
        Rect startRect;
        uint32_t edges = 0;
        bool detached = false;          // left the snapped state
        Snap snap = Snap::None;         // target under the pointer
    } drag;
    bool switcherOn = false;
    std::vector<Window*> switcherList;
    size_t switcherIndex = 0;
    std::vector<Hotkey> hotkeys;

    void inputKey(uint32_t code, bool down);
    void inputMotion(double dx, double dy);     // relative, device units
    void inputPosition(double x, double y);     // absolute, pixels
    void inputButton(uint32_t button, bool down);
    void inputScroll(double vertical, double horizontal);   // wheel clicks, +1 = away
    void noteActivity();
    void pointerMoved(bool motion = false);     // also after windows changed under it
    Window* windowAt(int x, int y, uint32_t* edges = nullptr) const;
    void setHover(Window* w);
    void sendPointer(Window* w, uint32_t kind, uint32_t button, uint32_t clicks, uint32_t serial);
    void sendKey(Window* w, uint32_t code, uint32_t down);
    Window* keyTarget() const;
    void updateCursor();
    bool globalShortcut(uint32_t code, bool down);
    void startMove(Window* w);
    void startResize(Window* w, uint32_t edges);
    void dragMotion();
    void endDrag(bool cancel);
    void switcherStep(int dir);
    void switcherEnd(bool commit);
    void sendSwitcher(uint32_t action);
    void setLayout(int index);
    void sendLayout(Client* only = nullptr);
    void updateLeds();
    void windowGoneFromInput(Window* w);
    void pingCheck(Client* c);
    void sendIdle(uint32_t seconds);

    // --- data.cpp: clipboard, drag and drop ---
    DataObject clipboard;
    uint32_t clipboardOwner = 0;
    struct Dnd {
        bool active = false, dropped = false;
        Client* source = nullptr;
        Window* sourceWin = nullptr;
        DataObject data;
        uint32_t actions = 0, status = 0;
        Buffer* icon = nullptr;
        int hotX = 0, hotY = 0;
        Window* target = nullptr;       // window under the pointer / drop receiver
        Nanos deadline = 0;             // a receiver that never finishes is given up
    } dnd;
    bool takeData(Client* c, uint16_t request, const luma_data& m, int fd, DataObject* out);
    void onClipboardSet(Client* c, const luma_data& m, int fd);
    void onClipboardGet(Client* c, const luma_clipboard_get& m);
    void sendClipboardChanged(Client* only = nullptr);
    void onDragStart(Client* c, Window* w, const luma_data& m, int fd);
    void onDragStatus(Client* c, Window* w, uint32_t value);
    void onDragFinish(Client* c, Window* w, uint32_t value);
    void dndMotion();
    void dndRelease();
    void dndEnd(uint32_t action);       // tells the source, frees everything
    void dndWindowGone(Window* w);
    void dndClientGone(Client* c);
    // Fills m.formats; with `withBytes` also makes a private shared-memory copy
    // for the receiver and returns its descriptor (-1: nothing or failure).
    int exportData(luma_data& m, const DataObject& d, const char* onlyMime, bool withBytes);
    void sendDrag(Window* to, uint16_t type);

    // --- shell.cpp: privileged requests and the information they need ---
    bool locked = false;
    uint32_t overviewMode = LUMA_OVERVIEW_OFF;
    std::unique_ptr<Overview> overview;
    void onShell(Client* c, uint16_t type, const uint8_t* data, size_t size);
    void onAppOpen(Client* c, const luma_app_open& m, size_t size);
    void onSetMenu(Client* c, const luma_text& m);
    void onBadge(Client* c, const luma_text& m);
    void subscribe(Client* c);
    void markInfo(Window* w) { if (w) w->infoDirty = true, infoDirty = true; }
    void markApp(Client* c) { if (c) c->appInfoDirty = true, infoDirty = true; }
    bool infoDirty = false, orderDirty = false;
    void flushInfo();
    void sendWindowInfo(Client* to, Window* w, uint32_t order);
    void sendAppInfo(Client* to, Client* app);
    void sendMenu(Client* to, Client* app);
    void sendWorkspace(Client* only = nullptr);
    void broadcastShell(const void* msg, size_t size);
    void setLocked(bool on, Client* by);
    void capture(Client* c, const luma_shell_capture& m);
    void setOverview(uint32_t mode);
    bool wantsInfo(const Window* w) const;
    void activateApp(Client* app);
    int prefQuality = 1, slowFrames = 0;        // adaptive quality (server.cpp)
    Nanos qualityLoweredAt = 0;
    Nanos themeCheckAt = 0;
    std::string themeMode = "light";
    bool resolveDark() const;

    // --- overview.cpp ---
    void overviewLayout();
    void overviewRelayout();                    // animated, after a window came or went
    void overviewScene(std::vector<Node>& out, Nanos t, bool below);
    bool overviewPointer(uint32_t kind, uint32_t button);       // true = consumed
    bool overviewKey(uint32_t code, bool down);
    Present overviewTarget(const Window* w, bool* has) const;
    void overviewWindowGone(Window* w);
    bool overviewVisible(Nanos t) const;        // on, or still fading out
};

// --- backend.h in one place: the display and the input devices -------------------
class Backend {
public:
    virtual ~Backend() = default;
    virtual const char* name() const = 0;
    virtual bool start(Server& server, std::string* error) = 0;
    virtual Rect screen() const = 0;
    // Copies finished pixels to the display; flush() ends a batch.
    virtual void writeRow(int x, int y, int w, const uint32_t* pixels) = 0;
    virtual void flush(const Rect& bounds) = 0;
    virtual int inputFd() const { return -1; }
    virtual void readInput(Server&) {}
    virtual bool setMode(int, int) { return false; }
    virtual void setLeds(unsigned) {}
    virtual void blank(bool) {}
    virtual const Surface* front() const { return nullptr; }    // headless: the "screen"
};
std::unique_ptr<Backend> makeHeadlessBackend(int w, int h);
std::unique_ptr<Backend> makeDeviceBackend();
#ifdef MINIOS_X11
std::unique_ptr<Backend> makeX11Backend();
#endif

}  // namespace ws
