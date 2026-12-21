/* Luma window server protocol, version 1.
 *
 * Transport: AF_UNIX SOCK_SEQPACKET at LUMA_SOCKET, or at the path in the
 * environment variable LUMA_DISPLAY (tests).  One message per packet:
 * struct luma_header followed by the body of its type; all integers are in
 * native byte order.  Variable parts follow the fixed structure directly.
 * Descriptors (shared memory) travel as SCM_RIGHTS in the same packet.
 *
 * Coordinates are physical pixels.  Window coordinates have their origin at
 * the window's top-left corner; the server clips to the window shape.
 *
 * Drawing: a client creates shared-memory buffers (32-bit premultiplied ARGB,
 * the libgfx format), draws into one that the server does not use, and commits
 * it with the damaged rectangles.  The server reads the pixels directly until
 * another buffer is committed, then sends LUMA_BUFFER_RELEASE.
 *
 * Geometry: the server decides.  It sends LUMA_CONFIGURE with a serial; the
 * client redraws at that size and passes the serial in its next commit.  The
 * window takes the size of the committed buffer.
 *
 * The server draws shadows, rounded corners and blurred materials; clients draw
 * everything inside, including the title bar. */
#ifndef LUMA_PROTOCOL_H
#define LUMA_PROTOCOL_H

#include <stdint.h>

#define LUMA_PROTOCOL_VERSION 1
#define LUMA_SOCKET "/Temporary/run/windowserver.sock"
#define LUMA_MAX_MESSAGE (96 * 1024)
#define LUMA_MAX_RECTS 32
#define LUMA_MAX_FORMATS 8

struct luma_header {
    uint16_t type;              /* enum luma_request / luma_event */
    uint16_t reserved;          /* 0 */
    uint32_t window;            /* client-chosen window id, 0 = none */
};
struct luma_rect {
    int32_t x, y, w, h;
};

/* ------------------------------------------------------------------------- */
enum luma_request {
    LUMA_HELLO = 1,
    LUMA_WINDOW_CREATE,
    LUMA_WINDOW_DESTROY,        /* header only */
    LUMA_WINDOW_TITLE,
    LUMA_WINDOW_LIMITS,
    LUMA_WINDOW_STATE,
    LUMA_WINDOW_GEOMETRY,
    LUMA_WINDOW_DRAG,
    LUMA_WINDOW_MATERIALS,
    LUMA_WINDOW_INPUT,
    LUMA_BUFFER_CREATE,         /* + descriptor */
    LUMA_BUFFER_DESTROY,
    LUMA_COMMIT,
    LUMA_SET_CURSOR,
    LUMA_SET_MENU,
    LUMA_CLIPBOARD_SET,         /* + descriptor */
    LUMA_CLIPBOARD_GET,
    LUMA_DRAG_START,            /* + descriptor */
    LUMA_DRAG_STATUS,
    LUMA_DRAG_FINISH,
    LUMA_APP_OPEN,
    LUMA_APP_BADGE,
    LUMA_IDLE_INHIBIT,
    LUMA_PONG,                  /* header only */

    /* Need LUMA_RIGHT_SHELL (or the right named in the comment). */
    LUMA_SHELL_SUBSCRIBE = 64,  /* header only: start receiving shell events */
    LUMA_SHELL_WINDOW,
    LUMA_SHELL_APP,
    LUMA_SHELL_MENU_ACTION,
    LUMA_SHELL_RESERVE,
    LUMA_SHELL_HOTKEY,
    LUMA_SHELL_ICON_RECT,
    LUMA_SHELL_WORKSPACE,
    LUMA_SHELL_OVERVIEW,
    LUMA_SHELL_LAYOUT,
    LUMA_SHELL_LOCK,            /* LUMA_RIGHT_LOCK */
    LUMA_SHELL_CAPTURE          /* LUMA_RIGHT_CAPTURE */
};

enum luma_event {
    LUMA_WELCOME = 128,
    LUMA_SCREEN,
    LUMA_CONFIGURE,
    LUMA_CLOSE,                 /* the user wants to close the window */
    LUMA_FRAME,
    LUMA_BUFFER_RELEASE,
    LUMA_POINTER,
    LUMA_SCROLL,
    LUMA_KEY,
    LUMA_POPUP_DONE,            /* dismissed: click outside, Escape, focus loss */
    LUMA_MENU_ACTION,
    LUMA_MENU_OPENING,          /* refresh enabled/checked states now */
    LUMA_CLIPBOARD_CHANGED,
    LUMA_CLIPBOARD_DATA,        /* + descriptor */
    LUMA_DRAG_ENTER,
    LUMA_DRAG_MOVE,
    LUMA_DRAG_LEAVE,
    LUMA_DRAG_DROP,             /* + descriptor */
    LUMA_DRAG_ENDED,            /* to the source */
    LUMA_OPEN,
    LUMA_OPEN_RESULT,
    LUMA_QUIT,                  /* please save and quit */
    LUMA_PING,
    LUMA_ERROR,                 /* then the connection is closed */

    LUMA_INFO_WINDOW = 192,
    LUMA_INFO_WINDOW_GONE,      /* header.window = global id */
    LUMA_INFO_APP,
    LUMA_INFO_APP_GONE,         /* header.window = client id */
    LUMA_INFO_MENU,
    LUMA_INFO_WORKSPACE,
    LUMA_INFO_LAYOUT,
    LUMA_HOTKEY,
    LUMA_SWITCHER,
    LUMA_IDLE,
    LUMA_CAPTURED               /* + descriptor */
};

/* --- Connection ------------------------------------------------------------- */
/* The session manager starts trusted components with a secret token in the
 * environment variable LUMA_TOKEN (32 hex digits); each token grants rights. */
#define LUMA_RIGHT_SHELL 1
#define LUMA_RIGHT_LOCK 2
#define LUMA_RIGHT_CAPTURE 4
struct luma_hello {
    struct luma_header h;
    uint32_t version;
    uint32_t flags;             /* 0 */
    uint8_t token[16];          /* zero = ordinary application */
    char app_id[64];            /* bundle name, e.g. "editor" */
    char app_name[64];          /* shown to the user */
};
struct luma_screen {            /* LUMA_WELCOME and LUMA_SCREEN */
    struct luma_header h;
    uint32_t version;
    uint32_t client;            /* this client's global id */
    uint32_t rights;
    int32_t width, height;
    float scale;                /* 1.0 = 100%: draw everything this much larger */
    struct luma_rect work;      /* area not covered by menu bar and dock */
};
struct luma_error {
    struct luma_header h;
    uint32_t request;           /* type of the offending message */
    uint32_t code;              /* errno value */
    char text[96];
};

/* --- Windows ------------------------------------------------------------------- */
enum luma_kind {
    LUMA_KIND_NORMAL = 0,
    LUMA_KIND_DIALOG,           /* centred over parent, blocks it when MODAL */
    LUMA_KIND_UTILITY,          /* floats above the application's windows */
    LUMA_KIND_POPUP,            /* menus, popovers: positioned by `anchor` */
    LUMA_KIND_TOOLTIP,          /* like popup, never takes input */
    /* With LUMA_RIGHT_SHELL.  Drawn in this order around normal windows. */
    LUMA_KIND_DESKTOP = 16,     /* below everything */
    LUMA_KIND_DOCK,
    LUMA_KIND_PANEL,            /* menu bar */
    LUMA_KIND_OVERLAY,          /* launcher, search, control centre */
    LUMA_KIND_NOTIFICATION,
    LUMA_KIND_LOCK              /* LUMA_RIGHT_LOCK: visible while locked */
};
#define LUMA_WF_RESIZABLE 0x001
#define LUMA_WF_MINIMIZABLE 0x002
#define LUMA_WF_CLOSABLE 0x004
#define LUMA_WF_ZOOMABLE 0x008
#define LUMA_WF_MODAL 0x010
#define LUMA_WF_NO_SHADOW 0x020
#define LUMA_WF_NO_FOCUS 0x040          /* never becomes the key window */
#define LUMA_WF_HIDDEN 0x080            /* stay invisible until shown by state */
#define LUMA_WF_NO_ANIMATION 0x100
#define LUMA_WF_ALL_WORKSPACES 0x200
#define LUMA_WF_GRAB 0x400              /* popup: gets all keys while open */

#define LUMA_AUTO INT32_MIN             /* x/y: the server chooses */

/* Popup placement: the side of `anchor` (in parent window coordinates) where
 * the popup goes; it flips or slides to stay on screen. */
enum luma_side { LUMA_BELOW = 0, LUMA_ABOVE, LUMA_RIGHT, LUMA_LEFT };

struct luma_window_create {
    struct luma_header h;
    uint32_t kind, flags;
    uint32_t parent;            /* window id of this client, or 0 */
    struct luma_rect rect;      /* x, y may be LUMA_AUTO; popups: size only */
    int32_t min_w, min_h, max_w, max_h;     /* 0 = no limit */
    int32_t radius;             /* corner radius in pixels */
    struct luma_rect anchor;
    uint32_t side;              /* enum luma_side */
    char title[128];
};
struct luma_window_title {
    struct luma_header h;
    char title[128];
};
struct luma_window_limits {
    struct luma_header h;
    int32_t min_w, min_h, max_w, max_h;
    uint32_t flags;             /* new LUMA_WF_* value */
    int32_t radius;
};
#define LUMA_STATE_FOCUSED 0x01
#define LUMA_STATE_MINIMIZED 0x02
#define LUMA_STATE_ZOOMED 0x04          /* fills the work area */
#define LUMA_STATE_FULLSCREEN 0x08
#define LUMA_STATE_SNAPPED 0x10
#define LUMA_STATE_RESIZING 0x20
#define LUMA_STATE_VISIBLE 0x40         /* on screen, at least partly */
#define LUMA_STATE_BLOCKED 0x80         /* a modal child is open */
struct luma_window_state {      /* request: MINIMIZED ZOOMED FULLSCREEN VISIBLE FOCUSED */
    struct luma_header h;
    uint32_t set, clear;
};
struct luma_window_geometry {   /* resize; x/y only for popups and shell kinds */
    struct luma_header h;
    struct luma_rect rect;      /* LUMA_AUTO = keep */
};
#define LUMA_EDGE_LEFT 1
#define LUMA_EDGE_RIGHT 2
#define LUMA_EDGE_TOP 4
#define LUMA_EDGE_BOTTOM 8
struct luma_window_drag {       /* start moving (edges 0) or resizing now */
    struct luma_header h;
    uint32_t serial;            /* of the LUMA_POINTER press */
    uint32_t edges;
};
/* Translucent areas: the server puts the blurred, tinted background below the
 * window's own (partly transparent) pixels. */
enum luma_material_kind {
    LUMA_MATERIAL_NONE = 0,
    LUMA_MATERIAL_SIDEBAR,
    LUMA_MATERIAL_TITLEBAR,
    LUMA_MATERIAL_MENU,
    LUMA_MATERIAL_PANEL,        /* menu bar */
    LUMA_MATERIAL_DOCK,
    LUMA_MATERIAL_OVERLAY,      /* full-screen launcher */
    LUMA_MATERIAL_HUD           /* notifications, control centre */
};
struct luma_material {
    struct luma_rect rect;
    int32_t radius;
    uint32_t kind;
};
struct luma_window_materials {
    struct luma_header h;
    uint32_t count;             /* <= LUMA_MAX_RECTS; replaces the old list */
    struct luma_material items[];
};
struct luma_window_input {      /* only these areas take the pointer */
    struct luma_header h;
    uint32_t count;             /* 0 = the whole window */
    struct luma_rect rects[];
};
struct luma_configure {
    struct luma_header h;
    uint32_t serial;
    uint32_t state;             /* LUMA_STATE_* */
    struct luma_rect rect;      /* on screen; draw a buffer of this size */
    uint32_t workspace;
};

/* --- Buffers ---------------------------------------------------------------------- */
struct luma_buffer_create {
    struct luma_header h;
    uint32_t buffer;            /* client-chosen, unique per connection */
    int32_t width, height;
    int32_t stride;             /* bytes */
    uint32_t opaque;            /* alpha is ignored */
};
struct luma_buffer {            /* LUMA_BUFFER_DESTROY, LUMA_BUFFER_RELEASE */
    struct luma_header h;
    uint32_t buffer;
};
struct luma_commit {
    struct luma_header h;
    uint32_t buffer;
    uint32_t serial;            /* newest LUMA_CONFIGURE taken into account */
    uint32_t flags;             /* LUMA_COMMIT_* */
    uint32_t count;             /* damage; 0 = everything */
    struct luma_rect damage[];
};
#define LUMA_COMMIT_FRAME 1     /* send LUMA_FRAME once it is on screen */
struct luma_frame {
    struct luma_header h;
    uint64_t time_ns;           /* CLOCK_MONOTONIC */
};

/* --- Input ---------------------------------------------------------------------------- */
#define LUMA_MOD_SHIFT 0x01
#define LUMA_MOD_CTRL 0x02
#define LUMA_MOD_ALT 0x04
#define LUMA_MOD_SUPER 0x08
#define LUMA_MOD_ALTGR 0x10
#define LUMA_MOD_CAPS 0x20
enum luma_pointer_kind {
    LUMA_POINTER_ENTER, LUMA_POINTER_LEAVE, LUMA_POINTER_MOVE,
    LUMA_POINTER_DOWN, LUMA_POINTER_UP
};
struct luma_pointer {           /* implicit grab from press to release */
    struct luma_header h;
    uint32_t kind;
    int32_t x, y;               /* window coordinates, may be outside */
    int32_t screen_x, screen_y;
    uint32_t button;            /* 1 left, 2 right, 3 middle, 4 back, 5 forward */
    uint32_t buttons;           /* bit (button - 1) */
    uint32_t mods;
    uint32_t clicks;            /* 1, 2, 3 for multi-clicks */
    uint32_t serial;
    uint64_t time_ns;
};
struct luma_scroll {
    struct luma_header h;
    int32_t x, y;
    float dx, dy;               /* in lines; positive dy = towards the end */
    uint32_t mods;
};
/* sym: a Unicode code point for printing keys in the active layout, otherwise
 * LUMA_SYM_KEY | KEY_* of <minios/input.h>.  `base` is the US-layout character
 * in lower case, for shortcuts that must work in every layout. */
#define LUMA_SYM_KEY 0x01000000u
struct luma_key {
    struct luma_header h;
    uint32_t down;              /* 0 up, 1 down, 2 repeat */
    uint32_t code;              /* KEY_* */
    uint32_t sym, base, mods;
    char text[8];               /* UTF-8 to insert, "" for none */
};
enum luma_cursor {
    LUMA_CURSOR_ARROW = 0, LUMA_CURSOR_TEXT, LUMA_CURSOR_HAND, LUMA_CURSOR_MOVE,
    LUMA_CURSOR_RESIZE_NS, LUMA_CURSOR_RESIZE_EW, LUMA_CURSOR_RESIZE_NESW,
    LUMA_CURSOR_RESIZE_NWSE, LUMA_CURSOR_CROSSHAIR, LUMA_CURSOR_NOT_ALLOWED,
    LUMA_CURSOR_WAIT, LUMA_CURSOR_GRAB, LUMA_CURSOR_GRABBING, LUMA_CURSOR_HIDDEN,
    LUMA_CURSOR_COUNT
};
struct luma_value {             /* LUMA_SET_CURSOR, LUMA_DRAG_STATUS/FINISH, ... */
    struct luma_header h;
    uint32_t value;
};

/* --- Menus --------------------------------------------------------------------------------
 * The application menu as text, one item per line:
 *     depth TAB id TAB flags TAB shortcut TAB icon TAB title
 * depth 0 = a menu in the menu bar.  flags: '-' separator, 'd' disabled,
 * 'c' checked, 's' has a submenu (following deeper lines).  shortcut is for
 * display ("Ctrl+Shift+S").  id > 0 comes back in LUMA_MENU_ACTION. */
struct luma_text {              /* LUMA_SET_MENU, LUMA_APP_BADGE */
    struct luma_header h;
    uint32_t length;
    char text[];                /* UTF-8, not terminated */
};

/* --- Clipboard, drag and drop, opening documents --------------------------------------------- */
/* All formats are provided at once in one shared memory object. */
struct luma_format {
    char mime[56];              /* "text/plain", "text/uri-list", "image/png" */
    uint32_t offset, size;
};
#define LUMA_DROP_COPY 1
#define LUMA_DROP_MOVE 2
#define LUMA_DROP_LINK 4
struct luma_data {
    /* CLIPBOARD_SET, DRAG_START (+fd); CLIPBOARD_CHANGED, DRAG_ENTER/MOVE
     * (no fd, sizes only); CLIPBOARD_DATA, DRAG_DROP (+fd) */
    struct luma_header h;
    int32_t x, y;               /* drag: window coordinates */
    uint32_t actions;           /* drag: LUMA_DROP_* offered / suggested */
    uint32_t mods;
    uint32_t icon;              /* DRAG_START: buffer id shown at the pointer */
    int32_t icon_x, icon_y;     /* hot spot inside it */
    uint32_t count;
    struct luma_format formats[LUMA_MAX_FORMATS];
};
struct luma_clipboard_get {
    struct luma_header h;
    char mime[56];
};
struct luma_app_open {          /* LUMA_APP_OPEN, LUMA_OPEN */
    struct luma_header h;
    char app_id[64];
    uint32_t length;            /* NUL separated paths/URLs; 0 = just activate */
    char payload[];
};
/* LUMA_OPEN_RESULT: struct luma_value, 1 = a running instance took it, 0 = not
 * running (the caller starts the program). */

/* --- Shell --------------------------------------------------------------------------------------- */
struct luma_info_window {
    struct luma_header h;       /* window = global window id */
    uint32_t client;            /* global client id */
    int32_t pid;
    uint32_t kind, state, flags, workspace;
    struct luma_rect rect;
    uint32_t order;             /* stacking position, 0 = top */
    char title[128];
};
struct luma_info_app {
    struct luma_header h;       /* window = global client id */
    int32_t pid;
    uint32_t uid;
    uint32_t active;            /* owns the focused window */
    uint32_t responding;
    char app_id[64], app_name[64];
    char badge[32];             /* text, or "progress:0.42" */
};
struct luma_info_menu {
    struct luma_header h;       /* window = client id */
    uint32_t length;
    char text[];
};
enum luma_shell_window_action {
    LUMA_ACT_FOCUS, LUMA_ACT_MINIMIZE, LUMA_ACT_RESTORE, LUMA_ACT_CLOSE,
    LUMA_ACT_ZOOM, LUMA_ACT_WORKSPACE /* value = index */
};
struct luma_shell_window {
    struct luma_header h;       /* window = global window id */
    uint32_t action, value;
};
enum luma_shell_app_action {
    LUMA_APP_ACTIVATE, LUMA_APP_HIDE, LUMA_APP_QUIT, LUMA_APP_KILL
};
struct luma_shell_app {
    struct luma_header h;       /* window = client id */
    uint32_t action;
};
struct luma_shell_menu_action {
    struct luma_header h;       /* window = client id */
    uint32_t item;              /* 0 = the menu is about to open */
};
struct luma_shell_reserve {     /* keep windows out of a screen edge */
    struct luma_header h;       /* window = the caller's panel or dock */
    uint32_t edge;              /* LUMA_EDGE_* */
    int32_t size;
};
struct luma_shell_hotkey {      /* LUMA_SHELL_HOTKEY; comes back as LUMA_HOTKEY */
    struct luma_header h;
    uint32_t id;
    uint32_t code;              /* KEY_*; KEY_LEFTMETA alone = tapping it */
    uint32_t mods;
    uint32_t down;              /* event only: 1 press, 0 release */
};
struct luma_shell_icon_rect {   /* target of the minimise animation */
    struct luma_header h;       /* window = global window id */
    struct luma_rect rect;      /* on screen */
};
struct luma_workspace {         /* LUMA_SHELL_WORKSPACE, LUMA_INFO_WORKSPACE */
    struct luma_header h;
    uint32_t current, count;
};
enum luma_overview { LUMA_OVERVIEW_OFF, LUMA_OVERVIEW_ALL, LUMA_OVERVIEW_APP, LUMA_OVERVIEW_DESKTOP };
/* LUMA_SHELL_OVERVIEW: struct luma_value with enum luma_overview (Mission
 * Control, windows of the active application, show the desktop).
 * LUMA_SHELL_LOCK: struct luma_value 1 = locked, 0 = unlocked. */
struct luma_layout {            /* LUMA_SHELL_LAYOUT (index only), LUMA_INFO_LAYOUT */
    struct luma_header h;
    uint32_t current, count;
    char names[8][8];           /* "US", "UA" */
};
struct luma_switcher {          /* Alt+Tab handling is done by the server */
    struct luma_header h;
    uint32_t action;            /* 1 start, 2 next, 3 previous, 4 commit, 5 cancel */
};
struct luma_idle {
    struct luma_header h;
    uint32_t seconds;           /* since the last input; sent at 60 s steps, 0 = active */
};
struct luma_shell_capture {
    struct luma_header h;       /* window = global window id, or 0 = screen */
    struct luma_rect rect;      /* w = 0: everything */
    uint32_t include_cursor;
};
struct luma_captured {          /* + descriptor with stride = width * 4 */
    struct luma_header h;
    int32_t width, height;      /* 0 = failed */
};

#endif
