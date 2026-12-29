#include "engine.h"

namespace wincompat
{
bool Process::rectCall(string_view fn, bool wide, Word& result, unsigned& count)
{
    auto call = [&](unsigned n, Word v) { count = n; result = v; return true; };
    Word a = arg(0);
    if (fn == "SetProcessDPIAware") return call(0, 1); // The virtual screen is always unscaled.
    if (fn == "GetDpiForWindow") return call(1, a == Main || control(a) ? 96 : 0);
    if (fn == "SetForegroundWindow") return call(1, a == Main && active);
    if (fn == "MessageBeep" || fn == "WinHelp") return call(fn == "WinHelp" ? 4 : 1, 0);
    if (fn == "IsDialogMessage" && !modal.gate) return call(2, 0);
    if (fn == "SystemParametersInfo") {
        Word at = arg(2);
        if (!at) return call(4, 0);
        if (a == 48) { // SPI_GETWORKAREA
            write(at, 8, 0);
            write(at + 8, 4, 1024);
            write(at + 12, 4, 768);
            return call(4, 1);
        }
        if (a == 41) { // SPI_GETNONCLIENTMETRICS
            unsigned size = read(at, 4), font = wide ? 92 : 60;
            if (size != 40 + 5 * font && size != 44 + 5 * font) return call(4, 0);
            auto* buf = span(at, size, Write);
            if (!buf) return call(4, 0);
            memset(buf + 4, 0, size - 4);
            for (unsigned i : {4u, 8u, 12u, 16u, 20u, 24 + font, 28 + font, 32 + 2 * font, 36 + 2 * font})
                write(at + i, 4, i == 4 ? 1 : 20);
            for (unsigned i : {24u, 32 + font, 40 + 2 * font, 40 + 3 * font, 40 + 4 * font}) {
                write(at + i, 4, -14);
                write(at + i + 16, 4, 400);
                putText(at + i + 28, "System", wide, 32);
            }
            return call(4, 1);
        }
        lastError = 87;
        return call(4, 0);
    }
    if (fn == "SetRect" || fn == "SetRectEmpty") {
        bool empty = fn == "SetRectEmpty";
        for (unsigned i = 0; i < 4; ++i) write(a + 4 * i, 4, empty ? 0 : arg(i + 1));
        return call(empty ? 1 : 5, 1);
    }
    if (fn == "OffsetRect" || fn == "InflateRect") {
        for (unsigned i = 0; i < 4; ++i) {
            Word value = arg(1 + i % 2);
            if (fn == "InflateRect" && i < 2) value = -value;
            write(a + i * 4, 4, read(a + i * 4, 4) + value);
        }
        return call(3, 1);
    }
    if (fn == "IntersectRect" || fn == "UnionRect" || fn == "CopyRect" || fn == "IsRectEmpty" || fn == "PtInRect") {
        struct Rect {
            int x, y, r, b;
            bool empty() const { return x >= r || y >= b; }
        };
        auto rect = [&](Word at) {
            return Rect{signed32(read(at, 4)), signed32(read(at + 4, 4)), signed32(read(at + 8, 4)), signed32(read(at + 12, 4))};
        };
        if (fn == "IsRectEmpty") return call(1, rect(a).empty());
        if (fn == "PtInRect") {
            auto box = rect(a);
            int x = signed32(arg(1)), y = signed32(info.x64 ? arg(1) >> 32 : arg(2));
            return call(info.x64 ? 2 : 3, x >= box.x && x < box.r && y >= box.y && y < box.b);
        }
        auto b = rect(arg(1));
        if (fn != "CopyRect") {
            auto c = rect(arg(2));
            if (fn == "IntersectRect")
                b = {std::max(b.x, c.x), std::max(b.y, c.y), std::min(b.r, c.r), std::min(b.b, c.b)};
            else if (b.empty()) b = c;
            else if (!c.empty())
                b = {std::min(b.x, c.x), std::min(b.y, c.y), std::max(b.r, c.r), std::max(b.b, c.b)};
            if (b.empty()) b = {};
        }
        write(a, 4, b.x);
        write(a + 4, 4, b.y);
        write(a + 8, 4, b.r);
        write(a + 12, 4, b.b);
        return call(fn == "CopyRect" ? 2 : 3, fn == "CopyRect" || !b.empty());
    }
    return false;
}
}
