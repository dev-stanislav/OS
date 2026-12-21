#include "util.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace web {

std::string lowerAscii(sv text) {
    std::string out(text);
    for (char& c : out) c = lowerChar(c);
    return out;
}

bool equalsIgnoreCase(sv a, sv b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (lowerChar(a[i]) != lowerChar(b[i])) return false;
    return true;
}

bool startsWithIgnoreCase(sv text, sv prefix) {
    return text.size() >= prefix.size() && equalsIgnoreCase(text.substr(0, prefix.size()), prefix);
}

sv trimSpace(sv text) {
    size_t a = 0, b = text.size();
    while (a < b && isSpace(text[a])) a++;
    while (b > a && isSpace(text[b - 1])) b--;
    return text.substr(a, b - a);
}

std::string collapseSpace(sv text) {
    std::string out;
    bool pending = false;
    for (char c : text) {
        if (isSpace(c)) { pending = !out.empty(); continue; }
        if (pending) out += ' ';
        pending = false;
        out += c;
    }
    return out;
}

std::vector<sv> splitSpace(sv text) {
    std::vector<sv> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && isSpace(text[i])) i++;
        size_t start = i;
        while (i < text.size() && !isSpace(text[i])) i++;
        if (i > start) out.push_back(text.substr(start, i - start));
    }
    return out;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | cp >> 6);
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | cp >> 12);
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | cp >> 18);
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

uint32_t decodeUtf8(const char* p, const char* end, int* length) {
    auto u = [&](int i) { return static_cast<unsigned char>(p[i]); };
    *length = 1;
    if (p >= end) { *length = 0; return 0; }
    uint32_t c = u(0);
    if (c < 0x80) return c;
    int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
    if (!n || c > 0xF4 || end - p < n) return 0xFFFD;
    uint32_t cp = c & (0xFF >> (n + 1));
    for (int i = 1; i < n; i++) {
        if ((u(i) & 0xC0) != 0x80) return 0xFFFD;
        cp = cp << 6 | (u(i) & 0x3F);
    }
    static const uint32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kMin[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0xFFFD;
    *length = n;
    return cp;
}

uint32_t lowerCodepoint(uint32_t c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3AB && c != 0x3A2) ||
        (c >= 0x410 && c <= 0x42F))
        return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x481) ||
        (c >= 0x48A && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F) || (c >= 0x1E00 && c <= 0x1EFF))
        return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E) || (c >= 0x4C1 && c <= 0x4CE))
        return (c & 1) ? c + 1 : c;
    if (c == 0x178) return 0xFF;
    if (c >= 0x386 && c <= 0x38F) {
        static const uint16_t kMap[] = {0x3AC, 0x387, 0x3AD, 0x3AE, 0x3AF, 0x38B, 0x3CC, 0x38D, 0x3CD, 0x3CE};
        return kMap[c - 0x386];
    }
    return c;
}

uint32_t upperCodepoint(uint32_t c) {
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3CB && c != 0x3C2) ||
        (c >= 0x430 && c <= 0x44F))
        return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    if (c == 0xFF) return 0x178;
    if (c == 0x3C2) return 0x3A3;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x481) ||
        (c >= 0x48A && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F) || (c >= 0x1E00 && c <= 0x1EFF))
        return c & ~1u;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E) || (c >= 0x4C1 && c <= 0x4CE))
        return (c & 1) ? c : c - 1;
    return c;
}

static std::string mapText(sv text, uint32_t (*map)(uint32_t)) {
    std::string out;
    out.reserve(text.size());
    const char* p = text.data();
    const char* end = p + text.size();
    while (p < end) {
        int n;
        uint32_t cp = decodeUtf8(p, end, &n);
        if (cp == 0xDF && map == upperCodepoint) out += "SS";
        else appendUtf8(out, map(cp));
        p += n;
    }
    return out;
}
std::string lowerText(sv text) { return mapText(text, lowerCodepoint); }
std::string upperText(sv text) { return mapText(text, upperCodepoint); }

size_t parseNumber(sv t, double* out) {
    size_t i = 0, n = t.size();
    if (i < n && (t[i] == '+' || t[i] == '-')) i++;
    size_t digits = i;
    while (i < n && isDigit(t[i])) i++;
    bool any = i > digits;
    if (i + 1 < n && t[i] == '.' && isDigit(t[i + 1])) {
        i++;
        while (i < n && isDigit(t[i])) i++;
        any = true;
    }
    if (!any) return 0;
    if (i < n && (t[i] == 'e' || t[i] == 'E')) {
        size_t j = i + 1;
        if (j < n && (t[j] == '+' || t[j] == '-')) j++;
        if (j < n && isDigit(t[j])) {
            while (j < n && isDigit(t[j])) j++;
            i = j;
        }
    }
    char buf[64];
    if (i >= sizeof buf) return 0;
    memcpy(buf, t.data(), i);
    buf[i] = 0;
    double v = strtod(buf, nullptr);
    if (!std::isfinite(v)) v = v > 0 ? 3.4e38 : -3.4e38;
    *out = v;
    return i;
}

bool parseInteger(sv t, int* out) {
    t = trimSpace(t);
    size_t i = 0;
    bool neg = false;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) neg = t[i++] == '-';
    if (i >= t.size() || !isDigit(t[i])) return false;
    long long v = 0;
    for (; i < t.size() && isDigit(t[i]); i++)
        if (v < 4000000000ll) v = v * 10 + (t[i] - '0');
    if (v > 2147483647ll) v = 2147483647ll;
    *out = int(neg ? -v : v);
    return true;
}

std::string formatNumber(double value) {
    char buf[40];
    if (value == std::floor(value) && std::fabs(value) < 1e15) snprintf(buf, sizeof buf, "%.0f", value);
    else snprintf(buf, sizeof buf, "%.6g", value);
    return buf;
}

}  // namespace web
