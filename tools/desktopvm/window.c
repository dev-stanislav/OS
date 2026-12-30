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

#ifdef STEAM
#include <sys/statvfs.h>
#define WIDTH 1120
#define HEIGHT 680
#else
#define WIDTH 960
#define HEIGHT 624
#endif
#define MAX_FRAME (2 * 1024 * 1024)
#define MAX_EVENTS 128

enum Action { Motion, Press, Release, Wheel, Key, Text, Reset };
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

#ifdef STEAM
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

static void release_buttons(void)
{
    for (int i = 1; i <= 3; ++i) set_button(i, 0);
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
                              XK_Page_Up, XK_Page_Down, XK_Insert};
    if (e.x >= WIDTH || e.y >= HEIGHT || e.mods > 7) return 0;
    if (e.kind <= Wheel) XTestFakeMotionEvent(display, 0, e.x, e.y, 0);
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
    case Key:
        if (e.detail < sizeof(special) / sizeof(special[0]))
            type_key(special[e.detail], e.mods, 0);
        else if (e.detail == 255 && e.value >= 32 && e.value <= 126)
            type_key(e.value, e.mods, 0);
        else return 0;
        break;
    case Text:
        if (e.value < 32 || (e.value >= 127 && e.value < 160) ||
            (e.value >= 0xd800 && e.value <= 0xdfff) || e.value > 0x10ffff) return 0;
        type_key(e.value <= 255 ? e.value : 0x01000000 | e.value, 0, 1);
        break;
    case Reset: release_buttons(); break;
    default: return 0;
    }
    return 1;
}

static int frame(tjhandle encoder)
{
    XImage *image = XGetImage(display, root, 0, 0, WIDTH, HEIGHT, AllPlanes, ZPixmap);
    if (!image) return 0;
#ifdef STEAM
    if (background_only(image)) {
        XDestroyImage(image);
        return starting();
    }
#endif
    unsigned char *jpeg = NULL;
    unsigned long size = 0;
    int ok = image->bits_per_pixel == 32 && image->bytes_per_line >= WIDTH * 4 &&
             !tjCompress2(encoder, (unsigned char *)image->data, WIDTH, image->bytes_per_line, HEIGHT, TJPF_BGRX,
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
#ifndef STEAM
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
#ifdef STEAM
        if (!visible()) {
            release_buttons();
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
    release_buttons();
    if (encoder) tjDestroy(encoder);
    if (stream >= 0) close(stream);
    XCloseDisplay(display);
    return status;
}
