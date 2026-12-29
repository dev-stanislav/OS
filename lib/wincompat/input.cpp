#include "engine.h"

namespace wincompat
{
namespace
{
// Only input delivered to this particular MiniOS view enters the virtual keyboard.
constexpr Byte Held = 0x80, Pressed = 1;
bool transition(Byte& value, bool down)
{
    bool wasDown = value & Held;
    if (down) value |= Held | (wasDown ? 0 : Pressed);
    else value &= ~Held;
    return wasDown;
}
}

void Process::pointerEvent(int x, int y, unsigned message)
{
    messageX = std::clamp(x, -32768, 32767);
    messageY = std::clamp(y, -32768, 32767);
    Word pos = uint16_t(messageX) | (Word(uint16_t(messageY)) << 16);
    unsigned flags = (keys[1] & Held ? 1 : 0) | (keys[2] & Held ? 2 : 0) | (keys[4] & Held ? 16 : 0) |
                     (keys[16] & Held ? 4 : 0) | (keys[17] & Held ? 8 : 0);
    post({Main, message, flags, pos});
}

void Runtime::move(int x, int y)
{
    if (p->active && p->window.visible) p->pointerEvent(x, y, 0x200);
}

void Runtime::mouse(int x, int y, bool down, unsigned button)
{
    if (!p->active || !p->window.visible || !button || button > 3) return;
    transition(p->keys[button == 3 ? 4 : button], down);
    p->pointerEvent(x, y, (down ? 0x201 : 0x202) + (button - 1) * 3);
}

void Runtime::key(unsigned code, bool down, unsigned character)
{
    if (!p->active || !p->window.visible || code >= 256) return;
    bool wasDown = transition(p->keys[code], down);
    Word flags = 1 | (wasDown ? 0x40000000u : 0) | (down ? 0 : 0x80000000u);
    p->post({Process::Main, down ? 0x100u : 0x101u, code, flags});
    if (down && character) p->post({Process::Main, 0x102, character, flags});
}

void Runtime::releaseKeys()
{
    for (unsigned i = 0; i < 256; ++i) {
        if (p->keys[i] & Held) {
            if (i == 1 || i == 2 || i == 4) mouse(p->messageX, p->messageY, false, i == 4 ? 3 : i);
            else key(i, false);
        }
        p->keys[i] = 0;
    }
    if (p->capture) p->post({p->capture, 0x215});
    p->capture = 0;
}

void Runtime::activate(bool active)
{
    if (p->active == active) return;
    if (!active) releaseKeys();
    p->active = active;
    if (p->window.visible) {
        p->post({Process::Main, 0x1c, Word(active)});
        p->post({Process::Main, active ? 7u : 8u});
    }
}

bool Process::inputCall(string_view fn, Word& result, unsigned& count)
{
    auto call = [&](unsigned n, Word v) {
        count = n;
        result = v;
        return true;
    };
    if (fn == "GetKeyState" || fn == "GetAsyncKeyState") {
        unsigned code = unsigned(arg(0));
        if (code >= 256 || !active) return call(1, 0);
        unsigned v = (keys[code] & Held) << 8;
        if (fn == "GetAsyncKeyState") {
            v |= keys[code] & Pressed;
            keys[code] &= ~Pressed;
        }
        return call(1, v);
    }
    if (fn == "GetKeyboardState") {
        auto* dest = span(arg(0), 256, Write);
        if (dest) for (unsigned i = 0; i < 256; ++i) dest[i] = keys[i] & Held;
        return call(1, dest != nullptr);
    }
    if (fn == "GetCursorPos") {
        write(arg(0), 4, messageX);
        write(arg(0) + 4, 4, messageY);
        return call(1, active);
    }
    if (fn == "GetMessagePos") return call(0, uint16_t(messageX) | (Word(uint16_t(messageY)) << 16));
    if (fn == "GetMessageTime") return call(0, uint32_t(ticks));
    if (fn == "SetCapture") {
        Word prev = capture;
        if (arg(0) == Main && window.exists && active) capture = Main;
        return call(1, prev);
    }
    if (fn == "GetCapture") return call(0, capture);
    if (fn == "ReleaseCapture") {
        Word prev = capture;
        if (prev) post({prev, 0x215});
        capture = 0;
        return call(0, prev != 0);
    }
    // Window coordinates are local to the virtual screen, whose origin is (0, 0).
    if (fn == "ScreenToClient" || fn == "ClientToScreen") {
        auto* item = control(arg(0));
        if (item) {
            Word pt = arg(1);
            int dir = fn == "ScreenToClient" ? -1 : 1;
            write(pt, 4, read(pt, 4) + dir * item->x);
            write(pt + 4, 4, read(pt + 4, 4) + dir * item->y);
        }
        return call(2, item || arg(0) == Main);
    }
    if (fn == "GetSystemMetrics") {
        switch (unsigned(arg(0))) {
        case 0: case 16: case 78: return call(1, 1024);
        case 1: case 17: case 79: return call(1, 768);
        case 2: case 3: return call(1, 17);
        case 4: return call(1, 23);
        case 11: case 12: case 13: case 14: return call(1, 32);
        case 19: case 80: return call(1, 1);
        case 32: case 33: return call(1, 8);
        case 43: return call(1, 3);
        default: return call(1, 0);
        }
    }
    if (fn == "AdjustWindowRect" || fn == "AdjustWindowRectEx") {
        Word at = arg(0);
        if (arg(1) & 0xc00000) {
            write(at, 4, read(at, 4) - 8);
            write(at + 4, 4, read(at + 4, 4) - 31);
            write(at + 8, 4, read(at + 8, 4) + 8);
            write(at + 12, 4, read(at + 12, 4) + 8);
        }
        return call(fn == "AdjustWindowRect" ? 3 : 4, 1);
    }
    return false;
}
}
