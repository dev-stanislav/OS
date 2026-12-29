#include "engine.h"
#include <cstdio>

namespace wincompat
{
namespace
{
string digits(Word x, unsigned base, bool upper)
{
    char data[66];
    char* p = data + sizeof(data);
    do {
        *--p = (upper ? "0123456789ABCDEF" : "0123456789abcdef")[x % base];
        x /= base;
    } while (x);
    return string(p, data + sizeof(data) - p);
}
}

// Parse format directives here so no guest format string or guest pointer
// can be handed to the MiniOS C library as an argument list.
string Process::format(Word fmt, bool wide, unsigned from, Word list)
{
    string f = text(fmt, wide), out;
    auto next = [&](unsigned size = 0) {
        if (!size) size = ptr();
        Word value;
        if (list) {
            value = read(list, size);
            list += std::max(size, ptr());
        } else {
            value = arg(from++);
            if (size == 8 && !info.x64) value |= arg(from++) << 32;
        }
        return value;
    };
    for (size_t i = 0; i < f.size() && state != State::Error; ++i) {
        if (out.size() >= MaxOutput) { fail("Formatted output too long"); break; }
        if (f[i] != '%') { out += f[i]; continue; }
        if (++i == f.size()) { fail("Incomplete format directive"); break; }
        if (f[i] == '%') { out += '%'; continue; }
        bool left = false, plus = false, space = false, zero = false, alt = false;
        for (; i < f.size(); ++i) {
            if (f[i] == '-') left = true;
            else if (f[i] == '+') plus = true;
            else if (f[i] == ' ') space = true;
            else if (f[i] == '0') zero = true;
            else if (f[i] == '#') alt = true;
            else break;
        }
        auto number = [&]() {
            if (i < f.size() && f[i] == '*') {
                ++i;
                int v = signed32(next());
                return std::max(-4096, std::min(4096, v));
            }
            int n = 0;
            while (i < f.size() && f[i] >= '0' && f[i] <= '9') n = std::min(4096, 10 * n + (f[i++] - '0'));
            return n;
        };
        int width = number(), precision = -1;
        if (width < 0) { left = true; width = -width; }
        if (i < f.size() && f[i] == '.') { ++i; precision = number(); }
        unsigned bits = 32;
        bool longString = wide;
        if (i < f.size() && (f[i] == 'l' || f[i] == 'w')) {
            longString = true;
            if (++i < f.size() && f[i] == 'l') { ++i; bits = 64; }
        } else if (i < f.size() && f[i] == 'h') {
            longString = false;
            bits = 16;
            if (++i < f.size() && f[i] == 'h') { ++i; bits = 8; }
        } else if (i < f.size() && (f[i] == 'z' || f[i] == 't' || f[i] == 'I' || f[i] == 'j')) {
            bits = f[i] == 'j' ? 64 : ptr() * 8;
            if (f[i++] == 'I' && i + 1 < f.size()) {
                if (f[i] == '6' && f[i + 1] == '4') { bits = 64; i += 2; }
                else if (f[i] == '3' && f[i + 1] == '2') { bits = 32; i += 2; }
            }
        }
        if (i >= f.size()) { fail("Incomplete format directive"); break; }
        char type = f[i];
        string prefix, value;
        if (type == 'd' || type == 'i' || type == 'u' || type == 'p' || type == 'o' || type == 'x' || type == 'X') {
            if (type == 'p') bits = ptr() * 8;
            Word u = next(bits == 64 ? 8 : 4) & mask(bits);
            if (type == 'd' || type == 'i') {
                if (u & sign(bits)) { prefix = "-"; u = -u & mask(bits); }
                else if (plus) prefix = "+";
                else if (space) prefix = " ";
            }
            unsigned base = type == 'x' || type == 'X' || type == 'p' ? 16 : type == 'o' ? 8 : 10;
            value = digits(u, base, type == 'X' || type == 'p');
            if (type == 'p') precision = int(ptr()) * 2;
            if (!u && !precision) value.clear();
            if (precision >= 0) zero = false;
            if (int(value.size()) < precision) value = string(precision - value.size(), '0') + value;
            if (alt && u && base == 16) prefix = type == 'X' ? "0X" : "0x";
            if (alt && base == 8 && (value.empty() || value[0] != '0')) prefix = "0";
        } else if (type == 's' || type == 'S') {
            Word address = next();
            value = address ? text(address, type == 'S' ? !wide : longString,
                                   precision >= 0 ? unsigned(precision) : MaxString) : "(null)";
            zero = false;
        } else if (type == 'c' || type == 'C') {
            unsigned ch = unsigned(next());
            if ((type == 'C') ? !wide : longString) {
                char raw[] = {char(ch), char(ch >> 8)};
                value = decodeWide(string_view(raw, 2));
            } else value = char(ch);
            zero = false;
        } else if (type == 'f' || type == 'F' || type == 'g' || type == 'G' || type == 'e' || type == 'E') {
            Word raw = next(8);
            double d;
            memcpy(&d, &raw, 8);
            char buffer[384];
            int places = precision < 0 ? 6 : std::min(32, precision);
            const char* spec = type == 'e' || type == 'E' ? "%.*e" : type == 'g' || type == 'G' ? "%.*g" : "%.*f";
            std::snprintf(buffer, sizeof buffer, spec, places, d);
            value = buffer;
            if (value.size() && value[0] == '-') { prefix = "-"; value.erase(0, 1); }
            else if (plus) prefix = "+";
            else if (space) prefix = " ";
        } else {
            fail("Unsupported format directive");
            break;
        }
        int pad = std::max(0, width - int(value.size() + prefix.size()));
        if (!left && !zero) out += string(pad, ' ');
        out += prefix;
        if (!left && zero) out += string(pad, '0');
        out += value;
        if (left) out += string(pad, ' ');
    }
    if (out.size() > MaxOutput) { fail("Formatted output too long"); return {}; }
    return out;
}
}
