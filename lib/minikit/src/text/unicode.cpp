#include "unicode.h"

#include <algorithm>

namespace mk::utf {

char32_t decode(std::string_view s, size_t* pos)
{
    size_t i = *pos;
    auto byte = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    unsigned c = byte(i);
    if (c < 0x80) {
        *pos = i + 1;
        return c;
    }
    int extra = c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 0;
    char32_t cp = extra == 1 ? c & 0x1F : extra == 2 ? c & 0x0F : c & 0x07;
    bool ok = extra > 0 && s.size() - i > static_cast<size_t>(extra);
    for (int k = 1; ok && k <= extra; k++) {
        ok = (byte(i + k) & 0xC0) == 0x80;
        cp = cp << 6 | (byte(i + k) & 0x3F);
    }
    // Overlong forms, surrogates and values beyond Unicode.
    if (ok && ((extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) || cp > 0x10FFFF ||
               (cp >= 0xD800 && cp < 0xE000)))
        ok = false;
    *pos = i + (ok ? extra + 1 : 1);
    return ok ? cp : 0xDC00 + c;
}

void append(std::string& out, char32_t cp)
{
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | cp >> 6);
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | cp >> 12);
        out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | cp >> 18);
        out += static_cast<char>(0x80 | (cp >> 12 & 0x3F));
        out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

size_t charStart(std::string_view s, size_t pos)
{
    if (pos >= s.size()) return s.size();
    size_t p = pos;
    for (int k = 0; k < 3 && p > 0 && (s[p] & 0xC0) == 0x80; k++) p--;
    // Stray continuation bytes are characters of their own.
    size_t next = p;
    decode(s, &next);
    return next > pos ? p : pos;
}

int length(std::string_view s)
{
    int n = 0;
    for (size_t i = 0; i < s.size(); n++) decode(s, &i);
    return n;
}

struct Range {
    char32_t first, last;
};
static bool inside(const Range* table, size_t count, char32_t c)
{
    size_t low = 0, high = count;
    while (low < high) {
        size_t mid = (low + high) / 2;
        if (c > table[mid].last) low = mid + 1;
        else if (c < table[mid].first) high = mid;
        else return true;
    }
    return false;
}

// Characters that attach to the previous one (Grapheme_Extend, spacing marks,
// emoji modifiers and tags) in the scripts most likely to be met.
static const Range kExtend[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x05BF, 0x05BF}, {0x05C1, 0x05C2},
    {0x05C4, 0x05C5}, {0x05C7, 0x05C7}, {0x0610, 0x061A}, {0x064B, 0x065F}, {0x0670, 0x0670},
    {0x06D6, 0x06DC}, {0x06DF, 0x06E4}, {0x06E7, 0x06E8}, {0x06EA, 0x06ED}, {0x0711, 0x0711},
    {0x0730, 0x074A}, {0x07A6, 0x07B0}, {0x07EB, 0x07F3}, {0x0816, 0x0819}, {0x081B, 0x0823},
    {0x0825, 0x0827}, {0x0829, 0x082D}, {0x08D3, 0x08E1}, {0x08E3, 0x0903}, {0x093A, 0x093C},
    {0x093E, 0x094F}, {0x0951, 0x0957}, {0x0962, 0x0963}, {0x0981, 0x0983}, {0x09BC, 0x09BC},
    {0x09BE, 0x09CD}, {0x09D7, 0x09D7}, {0x0A01, 0x0A03}, {0x0A3C, 0x0A51}, {0x0A81, 0x0A83},
    {0x0ABC, 0x0ABC}, {0x0ABE, 0x0ACD}, {0x0B01, 0x0B03}, {0x0B3C, 0x0B3C}, {0x0B3E, 0x0B57},
    {0x0B82, 0x0B82}, {0x0BBE, 0x0BCD}, {0x0C00, 0x0C04}, {0x0C3E, 0x0C56}, {0x0C81, 0x0C83},
    {0x0CBC, 0x0CBC}, {0x0CBE, 0x0CD6}, {0x0D00, 0x0D03}, {0x0D3B, 0x0D3C}, {0x0D3E, 0x0D4D},
    {0x0E31, 0x0E31}, {0x0E33, 0x0E3A}, {0x0E47, 0x0E4E}, {0x0EB1, 0x0EB1}, {0x0EB3, 0x0EBC},
    {0x0EC8, 0x0ECD}, {0x0F71, 0x0F84}, {0x135D, 0x135F}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF},
    {0x200C, 0x200D}, {0x20D0, 0x20F0}, {0x302A, 0x302F}, {0x3099, 0x309A}, {0xFE00, 0xFE0F},
    {0xFE20, 0xFE2F}, {0x1F3FB, 0x1F3FF}, {0xE0020, 0xE007F}, {0xE0100, 0xE01EF},
};
static bool extends(char32_t c)
{
    return c >= 0x300 && inside(kExtend, sizeof(kExtend) / sizeof(kExtend[0]), c);
}
static bool pictograph(char32_t c)
{
    return (c >= 0x2190 && c < 0x2C00) || (c >= 0x1F000 && c < 0x20000) || c == 0xA9 || c == 0xAE;
}
static bool regional(char32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }
// Hangul syllables may be written as sequences of leading, vowel, trailing parts.
static int hangul(char32_t c)
{
    if (c >= 0x1100 && c < 0x1160) return 1;
    if (c >= 0x1160 && c < 0x11A8) return 2;
    if (c >= 0x11A8 && c < 0x1200) return 3;
    if (c >= 0xAC00 && c < 0xD7A4) return (c - 0xAC00) % 28 ? 5 : 4;
    return 0;
}

size_t nextGrapheme(std::string_view s, size_t pos)
{
    if (pos >= s.size()) return s.size();
    char32_t previous = decode(s, &pos);
    if (previous == '\r' && pos < s.size() && s[pos] == '\n') return pos + 1;
    if (previous < 0x20) return pos;
    bool flag = regional(previous), picture = pictograph(previous);
    while (pos < s.size()) {
        size_t next = pos;
        char32_t c = decode(s, &next);
        int a = hangul(previous), b = hangul(c);
        bool join = extends(c) || (previous == 0x200D && picture && pictograph(c)) ||
                    (flag && regional(c)) || (a == 1 && b && b != 3) ||
                    ((a == 2 || a == 4) && (b == 2 || b == 3)) || ((a == 3 || a == 5) && b == 3);
        if (!join) break;
        if (regional(c)) flag = false;          // a flag is exactly two
        previous = c;
        pos = next;
    }
    return pos;
}

size_t graphemeStart(std::string_view s, size_t pos)
{
    if (pos >= s.size()) return s.size();
    if (pos == 0) return 0;
    // Back to something that surely starts a cluster, then forwards again.
    size_t p = charStart(s, pos);
    for (int k = 0; k < 64 && p > 0; k++) {
        size_t q = p;
        char32_t c = decode(s, &q);
        if (c < 0x300 && c != '\n') break;
        p = charStart(s, p - 1);
    }
    for (;;) {
        size_t next = nextGrapheme(s, p);
        if (next > pos) return p;
        p = next;
    }
}
size_t prevGrapheme(std::string_view s, size_t pos)
{
    pos = std::min(pos, s.size());
    return pos == 0 ? 0 : graphemeStart(s, pos - 1);
}

bool isSpace(char32_t c)
{
    return c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200B) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000 || c == 0xFEFF;
}
bool isWord(char32_t c)
{
    if (c < 0x80) return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_';
    if (c < 0xC0) return c == 0xAA || c == 0xB5 || c == 0xBA;
    if (c == 0xD7 || c == 0xF7) return false;
    if (isSpace(c) || (c >= 0x2010 && c < 0x2070) || (c >= 0x20A0 && c < 0x20D0)) return false;
    if ((c >= 0x2190 && c < 0x2C00) || (c >= 0x2E00 && c < 0x2E80) || (c >= 0x3001 && c < 0x3005) ||
        (c >= 0x3008 && c < 0x3012) || (c >= 0xDC00 && c < 0xDD00) || (c >= 0xFF01 && c < 0xFF10))
        return false;
    return c < 0x1F000 || c >= 0x20000;
}
static int wordClass(char32_t c)
{
    return isSpace(c) ? 0 : isWord(c) || extends(c) ? 2 : 1;
}

size_t nextWord(std::string_view s, size_t pos)
{
    size_t p = std::min(pos, s.size());
    int kind = 0;
    while (p < s.size()) {
        size_t next = p;
        int k = wordClass(decode(s, &next));
        if (kind && k != kind) break;
        if (k) kind = k;
        p = next;
    }
    return p;
}
size_t prevWord(std::string_view s, size_t pos)
{
    size_t p = std::min(pos, s.size());
    int kind = 0;
    while (p > 0) {
        size_t start = charStart(s, p - 1), next = start;
        int k = wordClass(decode(s, &next));
        if (kind && k != kind) break;
        if (k) kind = k;
        p = start;
    }
    return p;
}
void wordAt(std::string_view s, size_t pos, size_t* start, size_t* end)
{
    if (s.empty()) {
        *start = *end = 0;
        return;
    }
    size_t p = charStart(s, std::min(pos, s.size() - 1)), next = p;
    int kind = wordClass(decode(s, &next));
    *start = p;
    *end = next;
    while (*end < s.size()) {
        next = *end;
        if (wordClass(decode(s, &next)) != kind) break;
        *end = next;
    }
    while (*start > 0) {
        size_t before = charStart(s, *start - 1);
        next = before;
        if (wordClass(decode(s, &next)) != kind) break;
        *start = before;
    }
}

char32_t fold(char32_t c)
{
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c >= 0xC0 && c <= 0xDE) return c == 0xD7 ? c : c + 32;
    if (c >= 0x100 && c < 0x180) {
        if (c == 0x130 || c == 0x131 || c == 0x138 || c == 0x149 || c == 0x17F) return c;
        if (c == 0x178) return 0xFF;
        bool odd = (c >= 0x139 && c <= 0x148) || c >= 0x179;    // upper case is odd here
        return odd ? (c & 1 ? c + 1 : c) : c | 1;
    }
    if (c >= 0x391 && c <= 0x3AB) return c == 0x3A2 ? c : c + 32;
    switch (c) {
    case 0x386: return 0x3AC;
    case 0x388: case 0x389: case 0x38A: return c + 37;
    case 0x38C: return 0x3CC;
    case 0x38E: case 0x38F: return c + 63;
    case 0x3C2: return 0x3C3;                                   // final sigma
    case 0x4C0: return 0x4CF;
    case 0x1E9E: return 0xDF;
    }
    if (c >= 0x400 && c < 0x410) return c + 80;
    if (c >= 0x410 && c < 0x430) return c + 32;
    if ((c >= 0x460 && c < 0x482) || (c >= 0x48A && c < 0x4C0) || (c >= 0x4D0 && c < 0x530)) return c | 1;
    if (c >= 0x4C1 && c < 0x4CF) return c & 1 ? c + 1 : c;
    if (c >= 0x531 && c < 0x557) return c + 48;                 // Armenian
    if ((c >= 0x1E00 && c < 0x1E96) || (c >= 0x1EA0 && c < 0x1F00)) return c | 1;
    if (c >= 0xFF21 && c < 0xFF3B) return c + 32;               // full width
    return c;
}
std::string folded(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        size_t start = i;
        char32_t c = decode(s, &i), f = fold(c);
        if (f == c) out.append(s.substr(start, i - start));
        else append(out, f);
    }
    return out;
}

std::string clean(std::string_view s, Breaks breaks)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') continue;
            c = '\n';
        }
        if (c == '\n') out += breaks == Breaks::Keep ? '\n' : ' ';
        else if (c == '\t') out += breaks == Breaks::Keep ? '\t' : ' ';
        else if (c >= 0x20 && c != 0x7F) out += static_cast<char>(c);
    }
    return out;
}

}  // namespace mk::utf
