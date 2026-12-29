#include "raster.h"
#include <cstdio>
#include <initializer_list>

using namespace wincompat;

int graphics(const string& image)
{
    Process p;
    if (!p.load(image, {})) return 1;
    p.window.width = 6;
    p.window.height = 4;
    p.window.exists = p.window.visible = true;
    p.cpu.r[SP] -= 256;
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (ok) return;
        ++failures;
        fprintf(stderr, "FAIL GDI %s: %s (%s)\n", p.info.x64 ? "x64" : "x86", what, p.error.c_str());
    };
    auto call = [&](const char* name, std::initializer_list<Word> args) {
        unsigned i = 0;
        for (auto arg : args) {
            if (p.info.x64 && i < 4) {
                constexpr unsigned regs[] = {CX, DX, R8, R9};
                p.cpu.r[regs[i]] = arg;
            } else p.setPointer(p.cpu.r[SP] + (i + 1) * p.ptr(), arg);
            ++i;
        }
        Word value = 0;
        unsigned n = 0;
        check(p.userCall(name, value, n) && n == i && p.state != State::Error, name);
        return value;
    };
    constexpr Word screen = Process::DC;
    Word dc = call("CreateCompatibleDC", {screen});
    Word buf = call("CreateCompatibleBitmap", {screen, 4, 3});
    Word old = call("SelectObject", {dc, buf});
    check(buf && old && dc && !call("DeleteObject", {buf}), "ownership of the selected bitmap");
    Word brush = call("CreateSolidBrush", {0x2244ee});
    Word base = call("SelectObject", {dc, brush});
    check(call("PatBlt", {dc, 0, 0, 4, 3, PatCopy}), "solid pattern");
    check(call("SetPixel", {dc, 2, 1, 0x00ff00}) == 0xff00, "set COLORREF");
    check(call("BitBlt", {screen, 1, 0, 4, 3, dc, 0, 0, SrcCopy}), "present a memory DC");
    check(call("GetPixel", {screen, 3, 1}) == 0xff00 && p.window.pixels[1] == 0xffee4422, "conversion to opaque ARGB");
    check(call("TransparentBlt", {screen, 0, 0, 6, 4, dc, 0, 0, 4, 3, 0x2244ee}), "transparent scaling");
    check(call("GetPixel", {screen, 3, 2}) == 0xff00 && p.window.pixels[0] == p.window.background, "color key");
    check(call("BitBlt", {dc, 1, 1, 3, 1, dc, 0, 1, SrcCopy}) && call("GetPixel", {dc, 3, 1}) == 0xff00,
          "overlap within one bitmap");
    check(call("BitBlt", {screen, 0xffffffff, 3, 4, 1, dc, 0, 1, SrcCopy}) &&
          call("GetPixel", {screen, 2, 3}) == 0xff00, "clip left edge");
    check(!call("BitBlt", {screen, 0, 0, 4, 3, dc, 0, 0, 123}), "unsupported raster operation fails");
    call("SelectObject", {dc, base});
    call("SelectObject", {dc, old});
    check(call("DeleteObject", {brush}) && call("DeleteObject", {buf}), "release drawing objects");

    Word header = p.reserve(40 + 256 * 4), bits = p.reserve(128), at = p.reserve(32);
    p.write(header, 4, 40);
    p.write(header + 4, 4, 2);
    p.write(header + 8, 4, 2);
    p.write(header + 12, 2, 1);
    p.write(header + 14, 2, 8);
    p.write(header + 44, 4, 0xff00aa);
    p.write(header + 48, 4, 0x123456);
    p.write(bits, 1, 1);
    p.write(bits + 4, 1, 2);
    check(call("StretchDIBits", {screen, 0, 0, 4, 4, 0, 0, 2, 2, bits, header, 0, SrcCopy}) == 2,
          "indexed DIB");
    check(p.window.pixels[1] == 0xff123456 && p.window.pixels[12] == 0xffff00aa, "bottom-up palette and DWORD padding");
    p.write(header + 14, 2, 24);
    p.write(header + 8, 4, 0xfffffffe);
    p.write(bits, 3, 0x102030);
    p.write(bits + 8, 3, 0xaabbcc);
    check(call("SetDIBitsToDevice", {screen, 0, 0, 2, 2, 0, 0, 0, 2, bits, header, 0}) == 2,
          "top-down DIB");
    check(p.window.pixels[0] == 0xff102030 && p.window.pixels[6] == 0xffaabbcc, "24-bit scanlines");
    p.write(header + 14, 2, 16);
    p.write(header + 16, 4, 3);
    p.write(header + 40, 4, 0xf800);
    p.write(header + 44, 4, 0x07e0);
    p.write(header + 48, 4, 0x001f);
    Word section = call("CreateDIBSection", {0, header, 0, at, 0, 0});
    Word address = p.pointer(at);
    check(section && address && p.lengthOf(address) >= 8, "writable section bits");
    p.write(address + 2, 2, 0xf800);
    p.write(address + 4, 2, 0x07e0);
    call("SelectObject", {dc, section});
    check(call("GetPixel", {dc, 1, 0}) == 0x0000ff && call("GetPixel", {dc, 0, 1}) == 0x00ff00, "RGB565");
    call("SetPixelV", {dc, 1, 1, 0xff0000});
    check(p.read(address + 6, 2) == 31, "section explicitly modified by GDI");
    check(call("GetObjectW", {section, 32, at}) == (p.info.x64 ? 32 : 24) &&
          p.pointer(at + (p.info.x64 ? 24 : 20)) == address, "DIB handle metadata");
    call("DeleteDC", {dc});
    check(call("DeleteObject", {section}) && !p.lengthOf(address), "section lifetime");
    p.write(header + 4, 4, 0x7fffffff);
    check(!call("CreateDIBSection", {0, header, 0, at, 0, 0}) && !p.pointer(at), "reject oversized bitmaps");
    p.write(header + 4, 4, 2);
    p.write(header + 8, 4, 0x80000000);
    check(!call("CreateDIBSection", {0, header, 0, at, 0, 0}), "reject invalid scan count");

    p.keys[37] = 0x81;
    check(call("GetAsyncKeyState", {37}) == 0x8001 && call("GetAsyncKeyState", {37}) == 0x8000,
          "only the first poll consumes the pressed bit");
    Word keyboard = p.reserve(256);
    check(call("GetKeyboardState", {keyboard}) && p.read(keyboard + 37, 1) == 0x80, "key state snapshot");
    for (int i = 0; i < 1000; ++i) p.pointerEvent(i, i * 2, 0x200);
    check(p.queue.size() == 1 && p.queue[0].l == (999 | (1998 << 16)), "mouse move coalescing");
    check(call("GetCursorPos", {at}) && p.read(at + 4, 4) == 1998, "local pointer position");
    printf("GDI and input %s: %d failures\n", p.info.x64 ? "x64" : "x86", failures);
    return failures;
}
