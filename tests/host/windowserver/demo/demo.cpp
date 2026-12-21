// luma-demo: a small real client of the window server for the scenario tests.
// It draws with libgfx what docs/DESIGN.md describes (far less than MiniKit
// does) so that screenshots of the compositor show believable windows.
//
//   luma-demo desktop                    wallpaper, menu bar and dock (LUMA_TOKEN)
//   luma-demo window [--title T] [--size WxH] [--at X,Y] [--sidebar] [--dark]
//                    [--dialog] [--slow MS] [--id APP]
// Keys are typed into the window; the title bar moves it, the lamps close,
// minimise and zoom; the right button opens a menu; Ctrl+C / Ctrl+V use the
// clipboard.
#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <base/files.h>
#include <base/strings.h>
#include <gfx/gfx.h>
#include <luma/protocol.h>
#include <minios/input.h>

namespace {

int sock = -1;
luma_screen screenInfo{};
gfx_font *fontRegular, *fontBold;
bool dark = false;
int slowMs = 0;

bool sendRaw(const void* data, size_t size, int fd = -1)
{
    struct iovec iov = {(void*)data, size};
    struct msghdr msg {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {0};
    if (fd >= 0) {
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        struct cmsghdr* cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cm), &fd, sizeof(int));
    }
    return sendmsg(sock, &msg, MSG_NOSIGNAL) == (ssize_t)size;
}
template <class T> void sendMsg(T& m, uint16_t type, uint32_t window = 0, int fd = -1)
{
    m.h.type = type;
    m.h.reserved = 0;
    m.h.window = window;
    sendRaw(&m, sizeof(m), fd);
}

struct Buffer {
    uint32_t id = 0;
    int w = 0, h = 0;
    uint32_t* px = nullptr;
    bool busy = false;
};
uint32_t nextBuffer = 1;

struct Window {
    uint32_t id = 0, kind = LUMA_KIND_NORMAL, state = 0, serial = 0;
    int w = 0, h = 0;
    std::vector<Buffer> buffers;
    void (*draw)(Window&, gfx_canvas&) = nullptr;
    bool opaque = true, dirty = true;
    std::string title, text;
    bool sidebar = false;
    int hoverLamp = -1;
    uint32_t parent = 0;
};
std::map<uint32_t, Window> windows;
uint32_t nextWindow = 1;

Buffer* freeBuffer(Window& w)
{
    for (size_t i = 0; i < w.buffers.size();) {
        Buffer& b = w.buffers[i];
        if (!b.busy && (b.w != w.w || b.h != w.h)) {    // wrong size: give it back
            munmap(b.px, (size_t)b.w * b.h * 4);
            luma_buffer d{};
            d.buffer = b.id;
            sendMsg(d, LUMA_BUFFER_DESTROY);
            w.buffers.erase(w.buffers.begin() + (long)i);
        } else {
            i++;
        }
    }
    for (Buffer& b : w.buffers)
        if (!b.busy) return &b;
    if (w.buffers.size() >= 4) return nullptr;          // wait for a release
    Buffer b;
    size_t bytes = (size_t)w.w * w.h * 4;
    int fd = minios_shm_create("luma-demo", bytes);
    if (fd < 0) return nullptr;
    b.px = (uint32_t*)mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (b.px == MAP_FAILED) {
        close(fd);
        return nullptr;
    }
    b.id = nextBuffer++;
    b.w = w.w;
    b.h = w.h;
    luma_buffer_create m{};
    m.buffer = b.id;
    m.width = b.w;
    m.height = b.h;
    m.stride = b.w * 4;
    m.opaque = w.opaque;
    sendMsg(m, LUMA_BUFFER_CREATE, 0, fd);
    close(fd);
    w.buffers.push_back(b);
    return &w.buffers.back();
}

void redraw(Window& w)
{
    if (!w.w || !w.h) return;
    Buffer* b = freeBuffer(w);
    if (!b) return;                     // stays dirty until a buffer comes back
    if (slowMs) usleep((useconds_t)slowMs * 1000);
    gfx_surface s = gfx_surface_wrap(b->px, b->w, b->h, b->w, w.opaque);
    gfx_canvas c;
    gfx_canvas_init(&c, &s);
    if (!w.opaque) gfx_clear(&s, gfx_rect_make(0, 0, b->w, b->h), 0);
    w.draw(w, c);
    gfx_canvas_finish(&c);
    for (Buffer& o : w.buffers) o.busy = o.busy || &o == b;
    luma_commit m{};
    m.buffer = b->id;
    m.serial = w.serial;
    sendMsg(m, LUMA_COMMIT, w.id);
    w.dirty = false;
}

// --- Colours of DESIGN.md -----------------------------------------------------------
gfx_color cWindow() { return dark ? 0xff262523 : 0xfff4f3f0; }
gfx_color cContent() { return dark ? 0xff1c1b1a : 0xffffffff; }
gfx_color cToolbar(bool active) { return dark ? (active ? 0xff32302d : 0xff292826) : (active ? 0xfffbfaf8 : 0xfff4f3f0); }
gfx_color cText() { return dark ? 0xfff2f0ec : 0xff26231f; }
gfx_color cSecondary() { return dark ? 0xffb8b3a9 : 0xff5f5a52; }
gfx_color cTertiary() { return dark ? 0xffa19b90 : 0xff6e685f; }
gfx_color cDisabled() { return dark ? 0xff69655e : 0xffa8a298; }
gfx_color cSeparator() { return dark ? 0x73000000 : 0x3326231f; }
gfx_color cAccent() { return dark ? 0xff1a7d93 : 0xff0b6e84; }

void text(gfx_canvas& c, gfx_font* f, float size, float x, float y, const std::string& s, gfx_color color)
{
    if (f) gfx_draw_text(&c, f, size, x, y, s.c_str(), -1, color);
}

void drawWindow(Window& w, gfx_canvas& c)
{
    bool active = w.state & LUMA_STATE_FOCUSED;
    float W = (float)w.w, H = (float)w.h;
    const float bar = 38, side = w.sidebar ? 184 : 0;
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, W, H), cWindow());
    // Content.
    gfx_fill_rect(&c, gfx_rectf_make(side, bar, W - side, H - bar), cContent());
    float y = bar + 30;
    text(c, fontBold, 20, side + 24, y, w.title, cText());
    y += 28;
    std::string shown = w.text.empty() ? "Type here." : w.text;
    if (fontRegular)
        gfx_draw_text_box(&c, fontRegular, 13, gfx_rectf_make(side + 24, y - 12, W - side - 48, H - y - 8),
                          shown.c_str(), -1, w.text.empty() ? cTertiary() : cText(), GFX_ALIGN_LEFT, 18, 0);
    // Title bar.
    gfx_fill_rect(&c, gfx_rectf_make(side, 0, W - side, bar), cToolbar(active));
    gfx_fill_rect(&c, gfx_rectf_make(side, bar - 1, W - side, 1), cSeparator());
    if (fontBold) {
        float tw = gfx_text_width(fontBold, 13, w.title.c_str(), -1);
        text(c, fontBold, 13, (W - tw) / 2, 24, w.title, active ? cText() : cTertiary());
    }
    // Sidebar: translucent, the server puts the blurred backdrop below.
    if (w.sidebar) {
        gfx_fill_rect(&c, gfx_rectf_make(side - 1, 0, 1, H), cSeparator());
        const char* rows[] = {"Recents", "Desktop", "Documents", "Downloads", "Pictures", "Music"};
        text(c, fontBold, 11, 16, 62, "Favourites", cTertiary());
        for (int i = 0; i < 6; i++) {
            float ry = 72 + (float)i * 28;
            if (i == 2) gfx_fill_rrect(&c, gfx_rectf_make(8, ry, side - 16, 28), 7, active ? cAccent() : (dark ? 0xff45423e : 0xffdcd9d3));
            gfx_fill_rrect(&c, gfx_rectf_make(17, ry + 7, 14, 14), 4, i == 2 && active ? 0xffffffff : cAccent());
            text(c, fontRegular, 13, 40, ry + 19, rows[i], i == 2 && active ? 0xffffffff : cText());
        }
    }
    // The three lamps: off, half, full.
    gfx_color lamp = active ? cSecondary() : cDisabled();
    for (int i = 0; i < 3; i++) {
        float cx = 10 + 10 + (float)i * 22, cy = bar / 2;
        if (w.hoverLamp == i) {
            gfx_fill_circle(&c, cx, cy, 8, i == 0 ? 0xffc2352f : (dark ? 0xffffb938 : 0xfff5a524));
        } else if (i == 2) {
            gfx_fill_circle(&c, cx, cy, 6, lamp);
        } else {
            gfx_path* p = gfx_path_create();
            if (!p) continue;
            gfx_path_ellipse(p, gfx_rectf_make(cx - 5.25f, cy - 5.25f, 10.5f, 10.5f));
            gfx_paint paint = gfx_paint_color(lamp);
            gfx_stroke_path(&c, p, &paint, 1.5f, GFX_CAP_BUTT, GFX_JOIN_ROUND);
            if (i == 1) {
                gfx_save(&c);
                gfx_clip_rect(&c, gfx_rectf_make(cx - 6, cy, 12, 6));
                gfx_fill_circle(&c, cx, cy, 5.25f, lamp);
                gfx_restore(&c);
            }
            gfx_path_destroy(p);
        }
    }
}

void drawMenu(Window& w, gfx_canvas& c)
{
    const char* rows[] = {"Cut", "Copy", "Paste", "", "Select all"};
    float y = 5;
    for (int i = 0; i < 5; i++) {
        if (!*rows[i]) {
            gfx_fill_rect(&c, gfx_rectf_make(12, y + 4, (float)w.w - 24, 1), cSeparator());
            y += 9;
            continue;
        }
        if (i == w.hoverLamp) gfx_fill_rrect(&c, gfx_rectf_make(5, y, (float)w.w - 10, 24), 6, cAccent());
        text(c, fontRegular, 13, 14, y + 17, rows[i], i == w.hoverLamp ? 0xffffffff : cText());
        y += 24;
    }
}

gfx_surface* wallpaper;
void drawDesktop(Window& w, gfx_canvas& c)
{
    if (wallpaper) {
        // Cover the screen, centred.
        float s = std::max((float)w.w / (float)wallpaper->width, (float)w.h / (float)wallpaper->height);
        float dw = (float)wallpaper->width * s, dh = (float)wallpaper->height * s;
        gfx_draw_image(&c, wallpaper, nullptr, gfx_rectf_make(((float)w.w - dw) / 2, ((float)w.h - dh) / 2, dw, dh), GFX_SMOOTH);
    } else {
        gfx_paint p = gfx_paint_linear(0, 0, 0xff274b5a, 0, (float)w.h, 0xffe9b872);
        gfx_path* path = gfx_path_create();
        if (path) {
            gfx_path_rect(path, gfx_rectf_make(0, 0, (float)w.w, (float)w.h));
            gfx_fill_path(&c, path, &p, GFX_NONZERO);
            gfx_path_destroy(path);
        }
    }
}

void drawPanel(Window& w, gfx_canvas& c)
{
    float x = 14;
    gfx_fill_circle(&c, x + 7, 14, 6, cText());
    x += 26;
    const char* items[] = {"Text Editor", "File", "Edit", "View", "Window", "Help"};
    for (int i = 0; i < 6; i++) {
        gfx_font* f = i == 0 ? fontBold : fontRegular;
        text(c, f, 13, x, 19, items[i], cText());
        x += (f ? gfx_text_width(f, 13, items[i], -1) : 40) + 20;
    }
    const char* clock = "Mon 21 Dec  14:05";
    if (fontRegular) text(c, fontRegular, 13, (float)w.w - gfx_text_width(fontRegular, 13, clock, -1) - 14, 19, clock, cText());
}

std::vector<gfx_svg*> dockIcons;
void drawDock(Window& w, gfx_canvas& c)
{
    // Inner line of the dock: white at 35 % (light) or 10 % (dark).
    gfx_stroke_rrect(&c, gfx_rectf_make(0.5f, 0.5f, (float)w.w - 1, (float)w.h - 1), 20, 1, dark ? 0x1affffff : 0x59ffffff);
    float x = 9;
    for (size_t i = 0; i < dockIcons.size(); i++) {
        gfx_svg_draw(&c, dockIcons[i], gfx_rectf_make(x, 7, 48, 48), cText());
        if (i < 2) {                    // running marks: half discs on the lower edge
            gfx_save(&c);
            gfx_clip_rect(&c, gfx_rectf_make(x, (float)w.h - (i ? 4.0f : 6.0f), 48, 6));
            gfx_fill_circle(&c, x + 24, (float)w.h, i ? 4.0f : 6.0f, i ? cSecondary() : (dark ? 0xffffb938 : 0xfff5a524));
            gfx_restore(&c);
        }
        x += 54;
    }
}

uint32_t createWindow(uint32_t kind, int x, int y, int w, int h, uint32_t flags, int radius,
                      void (*draw)(Window&, gfx_canvas&), bool opaque, const std::string& title,
                      uint32_t parent = 0, luma_rect anchor = {})
{
    Window win;
    win.id = nextWindow++;
    win.kind = kind;
    win.draw = draw;
    win.opaque = opaque;
    win.title = title;
    win.parent = parent;
    luma_window_create m{};
    m.kind = kind;
    m.flags = flags;
    m.parent = parent;
    m.rect = luma_rect{x, y, w, h};
    m.min_w = kind == LUMA_KIND_NORMAL ? 320 : 0;
    m.min_h = kind == LUMA_KIND_NORMAL ? 200 : 0;
    m.radius = radius;
    m.anchor = anchor;
    snprintf(m.title, sizeof(m.title), "%s", title.c_str());
    windows[win.id] = win;
    sendMsg(m, LUMA_WINDOW_CREATE, win.id);
    return win.id;
}

void setMaterial(uint32_t win, luma_rect rect, int radius, uint32_t kind)
{
    char raw[sizeof(luma_window_materials) + sizeof(luma_material)] = {0};
    luma_window_materials* m = (luma_window_materials*)raw;
    m->h = luma_header{LUMA_WINDOW_MATERIALS, 0, win};
    m->count = 1;
    m->items[0] = luma_material{rect, radius, kind};
    sendRaw(raw, sizeof(raw));
}

int lampAt(int x, int y)
{
    if (y < 9 || y >= 29) return -1;
    for (int i = 0; i < 3; i++)
        if (x >= 10 + i * 22 && x < 30 + i * 22) return i;
    return -1;
}

std::string clipboardText;
uint32_t menuWindow = 0, menuOwner = 0;

void setClipboard(const std::string& s)
{
    int fd = minios_shm_create("clip", s.size() ? s.size() : 1);
    if (fd < 0) return;
    if (pwrite(fd, s.data(), s.size(), 0) != (ssize_t)s.size()) {
        close(fd);
        return;
    }
    luma_data m{};
    m.count = 1;
    snprintf(m.formats[0].mime, sizeof(m.formats[0].mime), "text/plain");
    m.formats[0].size = (uint32_t)s.size();
    sendMsg(m, LUMA_CLIPBOARD_SET, 0, fd);
    close(fd);
}

bool handle(const uint8_t* data, size_t size, int fd)
{
    const luma_header& h = *(const luma_header*)data;
    auto it = windows.find(h.window);
    Window* w = it == windows.end() ? nullptr : &it->second;
    switch (h.type) {
    case LUMA_WELCOME:
    case LUMA_SCREEN: screenInfo = *(const luma_screen*)data; break;
    case LUMA_CONFIGURE: {
        if (!w) break;
        const luma_configure& c = *(const luma_configure*)data;
        if (c.rect.w != w->w || c.rect.h != w->h || ((c.state ^ w->state) & LUMA_STATE_FOCUSED)) w->dirty = true;
        w->w = c.rect.w;
        w->h = c.rect.h;
        w->state = c.state;
        w->serial = c.serial;
        if (w->sidebar) setMaterial(w->id, luma_rect{0, 0, 184, w->h}, 0, LUMA_MATERIAL_SIDEBAR);
        break;
    }
    case LUMA_BUFFER_RELEASE:
        for (auto& p : windows)
            for (Buffer& b : p.second.buffers)
                if (b.id == ((const luma_buffer*)data)->buffer) b.busy = false;
        break;
    case LUMA_CLOSE:
    case LUMA_QUIT: return false;
    case LUMA_PING: {
        luma_header pong{LUMA_PONG, 0, 0};
        sendRaw(&pong, sizeof(pong));
        break;
    }
    case LUMA_POPUP_DONE: {
        luma_header d{LUMA_WINDOW_DESTROY, 0, h.window};
        sendRaw(&d, sizeof(d));
        if (w)
            for (Buffer& b : w->buffers) munmap(b.px, (size_t)b.w * b.h * 4);
        windows.erase(h.window);
        if (menuWindow == h.window) menuWindow = 0;
        break;
    }
    case LUMA_POINTER: {
        if (!w) break;
        const luma_pointer& p = *(const luma_pointer*)data;
        if (w->kind == LUMA_KIND_POPUP) {
            int row = p.kind == LUMA_POINTER_LEAVE ? -1 : p.y < 5 ? -1 : p.y < 77 ? (p.y - 5) / 24 : p.y < 86 ? -1 : 4;
            if (row != w->hoverLamp) w->hoverLamp = row, w->dirty = true;
            if (p.kind == LUMA_POINTER_UP && row >= 0) {
                auto o = windows.find(menuOwner);
                if (o != windows.end()) {
                    if (row == 1) setClipboard(o->second.text);
                    if (row == 2) {
                        luma_clipboard_get g{};
                        snprintf(g.mime, sizeof(g.mime), "text/plain");
                        sendMsg(g, LUMA_CLIPBOARD_GET);
                    }
                    if (row == 0) setClipboard(o->second.text), o->second.text.clear(), o->second.dirty = true;
                }
                luma_header d{LUMA_WINDOW_DESTROY, 0, w->id};
                sendRaw(&d, sizeof(d));
                for (Buffer& b : w->buffers) munmap(b.px, (size_t)b.w * b.h * 4);
                windows.erase(w->id);
                menuWindow = 0;
            }
            break;
        }
        if (w->kind != LUMA_KIND_NORMAL && w->kind != LUMA_KIND_DIALOG) break;
        int lamp = p.kind == LUMA_POINTER_LEAVE ? -1 : lampAt(p.x, p.y);
        if (lamp != w->hoverLamp) w->hoverLamp = lamp, w->dirty = true;
        if (p.kind == LUMA_POINTER_DOWN && p.button == 1 && lamp < 0 && p.y < 38) {
            if (p.clicks == 2) {
                luma_window_state s{};
                (w->state & LUMA_STATE_ZOOMED ? s.clear : s.set) = LUMA_STATE_ZOOMED;
                sendMsg(s, LUMA_WINDOW_STATE, w->id);
            } else {
                luma_window_drag d{};
                d.serial = p.serial;
                sendMsg(d, LUMA_WINDOW_DRAG, w->id);
            }
        } else if (p.kind == LUMA_POINTER_UP && p.button == 1 && lamp >= 0) {
            if (lamp == 0) return false;
            luma_window_state s{};
            if (lamp == 1) s.set = LUMA_STATE_MINIMIZED;
            else (w->state & LUMA_STATE_ZOOMED ? s.clear : s.set) = LUMA_STATE_ZOOMED;
            sendMsg(s, LUMA_WINDOW_STATE, w->id);
        } else if (p.kind == LUMA_POINTER_DOWN && p.button == 2 && !menuWindow) {
            menuOwner = w->id;
            menuWindow = createWindow(LUMA_KIND_POPUP, 0, 0, 180, 115, 0, 10, drawMenu, false, "menu", w->id,
                                      luma_rect{p.x, p.y, 1, 1});
            setMaterial(menuWindow, luma_rect{0, 0, 180, 115}, 10, LUMA_MATERIAL_MENU);
        }
        break;
    }
    case LUMA_KEY: {
        if (!w) break;
        const luma_key& k = *(const luma_key*)data;
        if (!k.down) break;
        if ((k.mods & LUMA_MOD_CTRL) && k.base == 'c') {
            setClipboard(w->text);
        } else if ((k.mods & LUMA_MOD_CTRL) && k.base == 'v') {
            luma_clipboard_get g{};
            snprintf(g.mime, sizeof(g.mime), "text/plain");
            sendMsg(g, LUMA_CLIPBOARD_GET);
        } else if (k.sym == (LUMA_SYM_KEY | KEY_BACKSPACE)) {
            while (!w->text.empty() && ((unsigned char)w->text.back() & 0xc0) == 0x80) w->text.pop_back();
            if (!w->text.empty()) w->text.pop_back();
            w->dirty = true;
        } else if (k.sym == (LUMA_SYM_KEY | KEY_ENTER)) {
            w->text += "\n";
            w->dirty = true;
        } else if (k.text[0]) {
            w->text.append(k.text, strnlen(k.text, sizeof(k.text)));
            w->dirty = true;
        }
        break;
    }
    case LUMA_CLIPBOARD_DATA: {
        const luma_data& d = *(const luma_data*)data;
        if (fd >= 0 && d.count >= 1 && size >= sizeof(luma_data)) {
            std::string s(d.formats[0].size, 0);
            // The size was announced by the server; a short read simply ends the text.
            ssize_t n = pread(fd, s.data(), s.size(), d.formats[0].offset);
            s.resize(n > 0 ? (size_t)n : 0);
            for (auto& p : windows)
                if (p.second.state & LUMA_STATE_FOCUSED) p.second.text += s, p.second.dirty = true;
        }
        break;
    }
    default: break;
    }
    return true;
}

std::string arg(int argc, char** argv, const char* name, const char* def)
{
    for (int i = 2; i + 1 < argc; i++)
        if (!strcmp(argv[i], name)) return argv[i + 1];
    return def;
}
bool flag(int argc, char** argv, const char* name)
{
    for (int i = 2; i < argc; i++)
        if (!strcmp(argv[i], name)) return true;
    return false;
}

}  // namespace

int main(int argc, char** argv)
{
    std::string mode = argc > 1 ? argv[1] : "window";
    dark = flag(argc, argv, "--dark");
    slowMs = atoi(arg(argc, argv, "--slow", "0").c_str());
    const char* display = getenv("LUMA_DISPLAY");
    std::string path = display ? display : base::rootPath(LUMA_SOCKET);
    sock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path.c_str());
    if (sock < 0 || connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "luma-demo: cannot connect to %s: %s\n", path.c_str(), strerror(errno));
        return 1;
    }
    luma_hello hello{};
    hello.version = LUMA_PROTOCOL_VERSION;
    if (const char* token = getenv("LUMA_TOKEN"))
        for (int i = 0; i < 16 && strlen(token) == 32; i++) {
            unsigned v = 0;
            sscanf(token + 2 * i, "%2x", &v);
            hello.token[i] = (uint8_t)v;
        }
    std::string id = arg(argc, argv, "--id", mode == "desktop" ? "luma" : "demo");
    snprintf(hello.app_id, sizeof(hello.app_id), "%s", id.c_str());
    snprintf(hello.app_name, sizeof(hello.app_name), "%s", arg(argc, argv, "--title", "Demo").c_str());
    sendMsg(hello, LUMA_HELLO);

    std::string fonts = base::rootPath("/System/Library/Fonts");
    fontRegular = gfx_font_load((fonts + "/Inter-Regular.ttf").c_str());
    fontBold = gfx_font_load((fonts + "/Inter-SemiBold.ttf").c_str());

    alignas(8) static uint8_t buf[LUMA_MAX_MESSAGE];
    auto receive = [&](int timeoutMs) -> int {  // 1 handled, 0 timeout, -1 end
        struct pollfd p = {sock, POLLIN, 0};
        if (poll(&p, 1, timeoutMs) <= 0) return 0;
        struct iovec iov = {buf, sizeof(buf)};
        alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))];
        struct msghdr msg {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        ssize_t n = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
        if (n < (ssize_t)sizeof(luma_header)) return -1;
        int fd = -1;
        for (struct cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm))
            if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(cm), sizeof(int));
        if (((luma_header*)buf)->type == LUMA_ERROR) {
            fprintf(stderr, "luma-demo: server error: %s\n", ((luma_error*)buf)->text);
            return -1;
        }
        bool go = handle(buf, (size_t)n, fd);
        if (fd >= 0) close(fd);
        return go ? 1 : -1;
    };
    if (receive(5000) != 1) return 1;   // LUMA_WELCOME

    if (mode == "desktop") {
        int sw = screenInfo.width, sh = screenInfo.height;
        std::string wall = base::rootPath("/System/Library/Wallpapers/") + (dark ? "horizon-dark.jpg" : "horizon-light.jpg");
        wallpaper = gfx_image_load(wall.c_str());
        createWindow(LUMA_KIND_DESKTOP, 0, 0, sw, sh, 0, 0, drawDesktop, true, "Desktop");
        uint32_t panel = createWindow(LUMA_KIND_PANEL, 0, 0, sw, 28, LUMA_WF_NO_FOCUS, 0, drawPanel, false, "Menu bar");
        setMaterial(panel, luma_rect{0, 0, sw, 28}, 0, LUMA_MATERIAL_PANEL);
        luma_shell_reserve r{};
        r.edge = LUMA_EDGE_TOP;
        r.size = 28;
        sendMsg(r, LUMA_SHELL_RESERVE, panel);
        const char* apps[] = {"files", "editor", "browser", "terminal", "settings", "calculator", "music"};
        for (const char* a : apps)
            if (gfx_svg* svg = gfx_svg_load((base::rootPath("/System/Library/Icons/apps/") + a + ".svg").c_str()))
                dockIcons.push_back(svg);
        int dw = (int)dockIcons.size() * 54 + 12;
        if (dw < 120) dw = 120;
        uint32_t dock = createWindow(LUMA_KIND_DOCK, (sw - dw) / 2, sh - 66 - 8, dw, 66, LUMA_WF_NO_FOCUS, 20, drawDock, false, "Dock");
        setMaterial(dock, luma_rect{0, 0, dw, 66}, 20, LUMA_MATERIAL_DOCK);
        r.edge = LUMA_EDGE_BOTTOM;
        r.size = 66 + 16;
        sendMsg(r, LUMA_SHELL_RESERVE, dock);
    } else {
        int w = 640, h = 420, x = LUMA_AUTO, y = LUMA_AUTO;
        sscanf(arg(argc, argv, "--size", "640x420").c_str(), "%dx%d", &w, &h);
        sscanf(arg(argc, argv, "--at", "").c_str(), "%d,%d", &x, &y);
        bool dialog = flag(argc, argv, "--dialog");
        uint32_t flags = LUMA_WF_RESIZABLE | LUMA_WF_MINIMIZABLE | LUMA_WF_CLOSABLE | LUMA_WF_ZOOMABLE;
        uint32_t id2 = createWindow(dialog ? LUMA_KIND_DIALOG : LUMA_KIND_NORMAL, x, y, w, h, flags, 12, drawWindow, true,
                                    arg(argc, argv, "--title", "Demo"));
        windows[id2].sidebar = flag(argc, argv, "--sidebar");
        windows[id2].opaque = !windows[id2].sidebar;
        windows[id2].text = arg(argc, argv, "--text", "");
    }
    for (;;) {
        int r = receive(-1);
        // Take everything that is already there before drawing: only the
        // newest size matters.
        while (r == 1) r = receive(0);
        if (r < 0) break;
        for (auto& p : windows)
            if (p.second.dirty) redraw(p.second);
    }
    return 0;
}
