/* Runs only in the private desktop VM. The private Xvfb display has no TCP
 * listener. This process does not open any network socket, file chooser or
 * clipboard. All input comes from the foreground MiniOS view. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/XTest.h>
#include <turbojpeg.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef UBUNTU
#include <sys/statvfs.h>
#define WIDTH 1120
#define HEIGHT 680
#else
#define WIDTH 960
#define HEIGHT 624
#endif
#define MAX_FRAME (2 * 1024 * 1024)
#define MAX_EVENTS 128

enum Action { Motion, Press, Release, Wheel, Key, Text, Reset, Fit, KeyDown, KeyUp };
struct Event {
    uint8_t kind, detail;
    uint16_t x, y, mods;
    uint32_t value;
};

static Display *display;
static Window root;
static Atom clients;
static int stream;
static unsigned int buttons;
static unsigned char held[256];
static int fit;

struct Region { int x, y, width, height; };
static struct Region region = {0, 0, WIDTH, HEIGHT};

static int transfer(void *data, size_t length, int sending)
{
    unsigned char *at = data;
    while (length) {
        ssize_t n = sending ? write(stream, at, length) : read(stream, at, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        at += n;
        length -= n;
    }
    return 1;
}

static uint64_t milliseconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Zoom the X window, not its backing program. Fixed-size DirectDraw and
 * GDI games keep their original pixel coordinates and button hit targets. */
static struct Region active_region(void)
{
    struct Region full = {0, 0, WIDTH, HEIGHT};
    if (!fit) return full;
    if (buttons) return region;
    Atom property = XInternAtom(display, "_NET_ACTIVE_WINDOW", True), type;
    int bits;
    unsigned long count, left;
    unsigned char *data = NULL;
    if (!property) return full;
    Window window = None;
    if (XGetWindowProperty(display, root, property, 0, 1, False, XA_WINDOW, &type, &bits,
                           &count, &left, &data) == Success && type == XA_WINDOW && bits == 32 && count == 1)
        window = *(Window *)data;
    if (data) XFree(data);
    if (!window || window == root) return full;

    /* Include the enclosing window manager's title bar. */
    for (int i = 0; i < 8; ++i) {
        Window base, parent, *children = NULL;
        unsigned int n;
        if (!XQueryTree(display, window, &base, &parent, &children, &n)) return full;
        if (children) XFree(children);
        if (!parent || parent == root) break;
        window = parent;
    }
    XWindowAttributes attr;
    Window child;
    int x, y;
    if (!XGetWindowAttributes(display, window, &attr) || attr.map_state != IsViewable ||
        !XTranslateCoordinates(display, window, root, 0, 0, &x, &y, &child)) return full;
    int right = x + attr.width, bottom = y + attr.height;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (right > WIDTH) right = WIDTH;
    if (bottom > HEIGHT) bottom = HEIGHT;
    if (right - x < 96 || bottom - y < 64) return full;
    struct Region result = {x, y, right - x, bottom - y};
    return result;
}

/* Wait for a real client window. A process starting, an empty root window and
 * a fully initialized application are three different states. */
static int visible(void)
{
    Atom actual;
    int bits;
    unsigned long count, remaining;
    unsigned char *list = NULL;
    int shown = 0;
    if (XGetWindowProperty(display, root, clients, 0, 64, False, XA_WINDOW, &actual, &bits,
                           &count, &remaining, &list) == Success && actual == XA_WINDOW && bits == 32) {
        for (unsigned long i = 0; i < count; ++i) {
            XWindowAttributes attr;
            if (XGetWindowAttributes(display, ((Window *)list)[i], &attr) &&
                attr.map_state == IsViewable && attr.width >= 160 && attr.height >= 120) {
                shown = 1;
                break;
            }
        }
    }
    if (list) XFree(list);
    return shown;
}

/* A window may close between listing it and checking its attributes. */
static int xerror(Display *d, XErrorEvent *error)
{
    (void)d;
    if (error->error_code != BadWindow) _exit(1);
    return 0;
}

#ifdef UBUNTU
/* No window during updates and renderer restarts. Send only the total disk
 * usage, so MiniOS can display progress without parsing Steam's private logs. */
static int starting(void)
{
    struct statvfs fs;
    uint32_t response[] = {UINT32_MAX, 0};
    if (statvfs("/home", &fs) == 0 && fs.f_blocks >= fs.f_bfree)
        response[1] = ((uint64_t)(fs.f_blocks - fs.f_bfree) * fs.f_frsize) >> 20;
    return transfer(response, sizeof(response), 1);
}

static int background_only(XImage *image)
{
    /* Steam briefly maps a helper before drawing a window. Avoid switching
     * from the usage indicator to a completely empty desktop in between. */
    if (image->bits_per_pixel != 32 || image->bytes_per_line < WIDTH * 4) return 0;
    for (int y = 0; y < HEIGHT; y += 4) {
        const uint32_t *row = (const uint32_t *)(image->data + y * image->bytes_per_line);
        for (int x = 0; x < WIDTH; x += 4)
            if ((row[x] & 0xffffff) != 0x18222f) return 0;
    }
    return 1;
}
#endif

static void set_button(int button, int down)
{
    if (button < 1 || button > 3) return;
    unsigned int mask = 1u << button;
    if (!!(buttons & mask) == down) return;
    XTestFakeButtonEvent(display, button, down, 0);
    buttons ^= mask;
}

static void reset_input(void)
{
    for (int i = 1; i <= 3; ++i) set_button(i, 0);
    for (int code = 1; code < 256; ++code) {
        if (held[code]) XTestFakeKeyEvent(display, code, False, 0);
        held[code] = 0;
    }
}

static void key_event(KeySym sym, int down)
{
    KeyCode key = XKeysymToKeycode(display, sym);
    if (key) XTestFakeKeyEvent(display, key, down, 0);
}

static void type_key(KeySym sym, unsigned int mods, int text)
{
    KeyCode code = XKeysymToKeycode(display, sym);
    if (!code && text) {
        /* Xvfb starts with a US layout. Give non-Latin characters distinct
         * spare keycodes so a burst of UTF-8 text reaches Qt in order. */
        static unsigned int spare;
        int low, high;
        XDisplayKeycodes(display, &low, &high);
        if (high - low < 64) return;
        code = high - (spare++ % 32);
        KeySym row[2] = {sym, sym};
        XChangeKeyboardMapping(display, code, 2, row, 1);
        XSync(display, False);
    }
    if (!code) return;
    if (text && XkbKeycodeToKeysym(display, code, 0, 1) == sym &&
        XkbKeycodeToKeysym(display, code, 0, 0) != sym) mods |= 1;
    if (mods & 1) key_event(XK_Shift_L, True);
    if (mods & 2) key_event(XK_Control_L, True);
    if (mods & 4) key_event(XK_Alt_L, True);
    XTestFakeKeyEvent(display, code, True, 0);
    XTestFakeKeyEvent(display, code, False, 0);
    if (mods & 4) key_event(XK_Alt_L, False);
    if (mods & 2) key_event(XK_Control_L, False);
    if (mods & 1) key_event(XK_Shift_L, False);
}

static int dispatch(struct Event e)
{
    const KeySym special[] = {XK_Return, XK_BackSpace, XK_Delete, XK_Tab, XK_Escape,
                              XK_Left, XK_Right, XK_Up, XK_Down, XK_Home, XK_End,
                              XK_Page_Up, XK_Page_Down, XK_Insert, XK_Shift_L, XK_Shift_R,
                              XK_Control_L, XK_Control_R, XK_Alt_L, XK_Alt_R, XK_space,
                              XK_F1, XK_F2, XK_F3, XK_F4, XK_F5, XK_F6, XK_F7, XK_F8, XK_F9, XK_F10, XK_F11, XK_F12};
    if (e.x >= WIDTH || e.y >= HEIGHT || e.mods > 7) return 0;
    if (e.kind <= Wheel) {
        int x = region.x + e.x * region.width / WIDTH;
        int y = region.y + e.y * region.height / HEIGHT;
        XTestFakeMotionEvent(display, 0, x, y, 0);
    }
    switch (e.kind) {
    case Motion: break;
    case Press:
    case Release:
        if (!e.detail || e.detail > 3) return 0;
        set_button(e.detail, e.kind == Press);
        break;
    case Wheel:
        if (e.detail != 4 && e.detail != 5) return 0;
        XTestFakeButtonEvent(display, e.detail, True, 0);
        XTestFakeButtonEvent(display, e.detail, False, 0);
        break;
    case Fit:
        if (e.detail > 1) return 0;
        reset_input();
        fit = e.detail;
        break;
    case Key:
    case KeyDown:
    case KeyUp: {
        KeySym sym;
        if (e.detail < sizeof(special) / sizeof(special[0])) sym = special[e.detail];
        else if (e.detail == 255 && e.value >= 32 && e.value <= 126) sym = e.value;
        else return 0;
        if (e.kind == Key) type_key(sym, e.mods, 0);
        else {
            KeyCode code = XKeysymToKeycode(display, sym);
            int down = e.kind == KeyDown;
            if (code && held[code] != down) {
                XTestFakeKeyEvent(display, code, down, 0);
                held[code] = down;
            }
        }
        break;
    }
    case Text:
        if (e.value < 32 || (e.value >= 127 && e.value < 160) ||
            (e.value >= 0xd800 && e.value <= 0xdfff) || e.value > 0x10ffff) return 0;
        type_key(e.value <= 255 ? e.value : 0x01000000 | e.value, 0, 1);
        break;
    case Reset: reset_input(); break;
    default: return 0;
    }
    return 1;
}

static int frame(tjhandle encoder)
{
    region = active_region();
    XImage *image = XGetImage(display, root, region.x, region.y, region.width, region.height, AllPlanes, ZPixmap);
    if (!image) return 0;
#ifdef UBUNTU
    if (region.width == WIDTH && region.height == HEIGHT && background_only(image)) {
        XDestroyImage(image);
        return starting();
    }
#endif
    unsigned char *jpeg = NULL;
    unsigned long size = 0;
    int ok = image->bits_per_pixel == 32 && image->bytes_per_line >= region.width * 4 &&
             !tjCompress2(encoder, (unsigned char *)image->data, region.width, image->bytes_per_line, region.height,
                          TJPF_BGRX,
                          &jpeg, &size, TJSAMP_444, 91, TJFLAG_FASTDCT) && size > 0 && size <= MAX_FRAME;
    XDestroyImage(image);
    uint32_t length = size;
    if (ok) ok = transfer(&length, 4, 1) && transfer(jpeg, length, 1);
    if (jpeg) tjFree(jpeg);
    return ok;
}

static int run(const char *tag, pid_t child, tjhandle encoder)
{
    int damage_event, error;
    if (!XDamageQueryExtension(display, &damage_event, &error)) return 1;
    Damage damage = XDamageCreate(display, root, XDamageReportNonEmpty);
#ifndef UBUNTU
    uint64_t start = milliseconds();
    while (!visible()) {
        if (kill(child, 0) || milliseconds() - start > 60000) return 1;
        usleep(80000);
    }
    usleep(150000);
#endif
    if (!transfer((void *)tag, 32, 1)) return 1;
    unsigned int force = 1;
    uint64_t last = 0;
    for (;;) {
        uint32_t count, length = 0;
        struct Event events[MAX_EVENTS];
        if (!transfer(&count, 4, 0)) return 0;
        if (kill(child, 0)) return 0;
        if (count > MAX_EVENTS || !transfer(events, count * sizeof(struct Event), 0)) return 1;
#ifdef UBUNTU
        if (!visible()) {
            reset_input();
            fit = 0;
            /* The file manager is also available between visible programs. */
            for (uint32_t i = 0; i < count; ++i) {
                const struct Event *e = &events[i];
                if (e->kind == Key && e->mods == 6 && e->detail == 255 &&
                    (e->value == 'e' || e->value == 'i' || e->value == 'p' || e->value == 'w')) dispatch(*e);
            }
            XFlush(display);
            if (!starting()) return 0;
            force = 2;
            continue;
        }
#endif
        for (uint32_t i = 0; i < count; ++i) {
            if (!dispatch(events[i])) return 1;
            if (events[i].kind != Motion) force = 2;
        }
        XFlush(display);
        int changed = 0;
        while (XPending(display)) {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == damage_event + XDamageNotify) changed = 1;
        }
        uint64_t now = milliseconds();
        if (changed) XDamageSubtract(display, damage, None, None);
        if (changed || force || now - last >= 2500) {
            if (!frame(encoder)) return 1;
            if (force) --force;
            last = now;
        } else if (!transfer(&length, 4, 1)) return 0;
    }
}

int main(int argc, char **argv)
{
    if (argc != 3 || strlen(argv[1]) != 32 || sizeof(struct Event) != 12) return 1;
    pid_t child = atoi(argv[2]);
    if (child <= 1) return 1;
    display = XOpenDisplay(":1");
    if (!display) return 1;
    XSetErrorHandler(xerror);
    root = DefaultRootWindow(display);
    clients = XInternAtom(display, "_NET_CLIENT_LIST", False);
    stream = open("/dev/vport0p1", O_RDWR | O_CLOEXEC);
    tjhandle encoder = tjInitCompress();
    int status = stream >= 0 && encoder ? run(argv[1], child, encoder) : 1;
    reset_input();
    if (encoder) tjDestroy(encoder);
    if (stream >= 0) close(stream);
    XCloseDisplay(display);
    return status;
}
