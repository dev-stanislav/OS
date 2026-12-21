#include "testing.h"

#include <minikit/minikit.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/loop.h"
#include "core/theme.h"
#include "window/private.h"

namespace mk::testing {

static uint32_t serial = 1;

void begin(const Settings& s)
{
    EventLoop& loop = EventLoop::get();
    loop.useManualClock();
    menus::closeAll();
    {
        EventLoop::Scope scope;
        std::vector<Window*> list = allWindows();
        for (Window* w : list) w->destroy();
    }
    { EventLoop::Scope flush; }
    ThemeSettings t;
    t.mode = s.dark ? "dark" : "light";
    t.accent = s.accent;
    t.highContrast = s.highContrast;
    t.reduceMotion = s.reduceMotion;
    t.textScale = s.textScale;
    layoutScale = s.scale;
    applyTheme(t);
}

static void settle()
{
    EventLoop::Scope scope;
    std::vector<Window*> list = allWindows();
    for (Window* w : list) {
        tickAnimations(w);
        if (w->d->closing) continue;
        for (int i = 0; i < 4 && w->d->layoutNeeded; i++) w->d->layout();
    }
    tickAnimations(nullptr);
}

void advance(int ms)
{
    EventLoop& loop = EventLoop::get();
    for (;;) {
        while (loop.runDueWork()) {}
        settle();
        if (ms <= 0) break;
        int step = std::min(ms, 10);
        loop.advanceClock(static_cast<uint64_t>(step));
        ms -= step;
    }
    while (loop.runDueWork()) {}
}

static uint32_t modBits(Mods m)
{
    return (m.shift ? LUMA_MOD_SHIFT : 0u) | (m.ctrl ? LUMA_MOD_CTRL : 0u) | (m.alt ? LUMA_MOD_ALT : 0u) |
           (m.super ? LUMA_MOD_SUPER : 0u);
}
static luma_pointer pointer(Window* w, uint32_t kind, Point p, int button, int clicks, Mods mods)
{
    auto e = message<luma_pointer>(LUMA_POINTER, w->d->id);
    e.kind = kind;
    e.x = static_cast<int32_t>(p.x * layoutScale);
    e.y = static_cast<int32_t>(p.y * layoutScale);
    e.screen_x = e.x + w->d->screenRect.x;
    e.screen_y = e.y + w->d->screenRect.y;
    e.button = static_cast<uint32_t>(button);
    e.mods = modBits(mods);
    e.clicks = static_cast<uint32_t>(clicks);
    e.serial = serial++;
    return e;
}
static void send(Window* w, const luma_pointer& e)
{
    advance(0);
    EventLoop::Scope scope;
    w->d->pointerEvent(e);
}

void moveTo(Window* w, Point p) { send(w, pointer(w, LUMA_POINTER_MOVE, p, 0, 0, {})); }
void press(Window* w, Point p, int button, int clicks, Mods mods)
{
    moveTo(w, p);
    send(w, pointer(w, LUMA_POINTER_DOWN, p, button, clicks, mods));
}
void release(Window* w, Point p, int button, Mods mods) { send(w, pointer(w, LUMA_POINTER_UP, p, button, 1, mods)); }
void click(Window* w, Point p, int button, int clicks, Mods mods)
{
    uint32_t id = w->d->id;
    for (int i = 1; i <= clicks; i++) {
        if (!findWindow(id)) return;
        press(w, p, button, i, mods);
        if (!findWindow(id)) return;
        release(w, p, button, mods);
    }
    advance(0);
}
void click(View* v, int button, int clicks, Mods mods)
{
    advance(0);
    Window* w = v->window();
    if (w) click(w, v->frameInWindow().center(), button, clicks, mods);
}
void drag(Window* w, Point from, Point to, Mods mods)
{
    press(w, from, 1, 1, mods);
    for (int i = 1; i <= 8; i++) {
        float t = static_cast<float>(i) / 8;
        send(w, pointer(w, LUMA_POINTER_MOVE, {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t}, 0, 0, mods));
    }
    release(w, to, 1, mods);
    advance(0);
}
void wheel(Window* w, Point p, float dy, float dx, Mods mods)
{
    auto e = message<luma_scroll>(LUMA_SCROLL, w->d->id);
    e.x = static_cast<int32_t>(p.x * layoutScale);
    e.y = static_cast<int32_t>(p.y * layoutScale);
    e.dx = dx;
    e.dy = dy;
    e.mods = modBits(mods);
    advance(0);
    EventLoop::Scope scope;
    w->d->scrollEvent(e);
}

Window* keyWindow()
{
    // Popups with a grab come first.
    for (size_t i = allWindows().size(); i-- > 0;) {
        Window::Private* p = allWindows()[i]->d;
        if (p->kind == LUMA_KIND_POPUP && !p->closing) return p->window;
    }
    for (Window* w : allWindows())
        if (w->d->active && !w->d->closing) return w;
    return nullptr;
}

static void sendKey(luma_key e)
{
    advance(0);
    if (Window* w = keyWindow()) {
        e.h.window = w->d->id;
        uint32_t id = w->d->id;
        {
            EventLoop::Scope scope;
            e.down = 1;
            w->d->keyEvent(e);
        }
        if (Window::Private* p = findWindow(id)) {
            EventLoop::Scope scope;
            e.down = 0;
            p->keyEvent(e);
        }
    }
    advance(0);
}

// Code of a character on a US keyboard.
static uint32_t codeOf(uint32_t base)
{
    static const struct { const char* keys; int first; } rows[] = {
        {"1234567890-=", KEY_1}, {"qwertyuiop[]", KEY_Q}, {"asdfghjkl;'`", KEY_A}, {"\\zxcvbnm,./", KEY_BACKSLASH}};
    if (base == ' ') return KEY_SPACE;
    if (base > 32 && base < 127)
        for (const auto& row : rows)
            if (const char* at = strchr(row.keys, static_cast<int>(base))) return static_cast<uint32_t>(row.first + (at - row.keys));
    return 0;
}

void key(const char* text)
{
    Shortcut s(text);
    auto e = message<luma_key>(LUMA_KEY);
    e.code = s.code ? static_cast<uint32_t>(s.code) : codeOf(s.base);
    e.base = s.base;
    e.mods = modBits(s.mods);
    if (s.code == KEY_SPACE) e.base = ' ';
    if (e.base && !s.mods.ctrl && !s.mods.alt && !s.mods.super) {
        char utf8[4];
        int n = gfx_utf8_encode(e.base, utf8);
        memcpy(e.text, utf8, static_cast<size_t>(n));
    }
    sendKey(e);
}

void type(const char* text)
{
    int length = static_cast<int>(strlen(text)), at = 0;
    while (at < length) {
        int start = at;
        uint32_t c = gfx_utf8_next(text, length, &at);
        auto e = message<luma_key>(LUMA_KEY);
        memcpy(e.text, text + start, static_cast<size_t>(at - start));
        std::string low = base::lower(std::string(text + start, static_cast<size_t>(at - start)));
        e.base = low.size() == 1 ? static_cast<uint32_t>(low[0]) : 0;
        e.code = codeOf(e.base);
        e.sym = c;
        if (c >= 'A' && c <= 'Z') e.mods = LUMA_MOD_SHIFT;
        sendKey(e);
    }
}

int dropOn(Window* w, Point p, const DataBundle& data, int offered, Mods mods)
{
    advance(0);
    w->d->dragOver(p, data, offered, mods);
    int action = w->d->drop(p, data, offered, mods);
    advance(0);
    return action;
}

std::vector<Window*> popups()
{
    std::vector<Window*> result;
    for (Window* w : allWindows())
        if (w->d->popup() && !w->d->closing) result.push_back(w);
    return result;
}

int damagedPixels(Window* w)
{
    w->d->layout();
    int sum = 0;
    for (int i = 0; i < w->d->damage.count; i++) sum += w->d->damage.rects[i].w * w->d->damage.rects[i].h;
    return sum;
}
void clearDamage(Window* w)
{
    w->d->layout();
    gfx_region_clear(&w->d->damage);
}

bool savePng(const Image& image, const std::string& path)
{
    void* data = nullptr;
    size_t size = 0;
    if (!image || !gfx_image_encode_png(image.surface(), &data, &size)) return false;
    bool ok = base::writeFile(path, std::string_view(static_cast<char*>(data), size));
    free(data);
    return ok;
}
uint32_t pixelAt(const Image& image, int x, int y)
{
    if (x < 0 || y < 0 || x >= image.width() || y >= image.height()) return 0;
    const gfx_surface* s = image.surface();
    return s->pixels[y * s->stride + x];
}

}  // namespace mk::testing
