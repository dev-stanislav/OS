#include <base/strings.h>
#include <base/system.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "internal.h"

namespace base {
namespace detail {

uint32_t decodeUtf8(std::string_view text, size_t* pos)
{
    auto at = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
    size_t i = (*pos)++;
    uint32_t c = at(i);
    if (c < 0x80) return c;
    int more = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
    if (!more || i + more >= text.size()) return 0xFFFD;
    uint32_t code = c & (0x3F >> more);
    for (int k = 1; k <= more; k++) {
        if ((at(i + k) & 0xC0) != 0x80) return 0xFFFD;
        code = code << 6 | (at(i + k) & 0x3F);
    }
    // Overlong forms, surrogates and values past the last plane are malformed.
    if ((more == 2 && code < 0x800) || (more == 3 && code < 0x10000) || code > 0x10FFFF ||
        (code >= 0xD800 && code < 0xE000))
        return 0xFFFD;
    *pos = i + more + 1;
    return code;
}

void appendUtf8(std::string* out, uint32_t c)
{
    if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
    if (c < 0x80) {
        out->push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out->push_back(static_cast<char>(0xC0 | c >> 6));
        out->push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | c >> 12));
        out->push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | c >> 18));
        out->push_back(static_cast<char>(0x80 | (c >> 12 & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

uint32_t lowerCode(uint32_t c)
{
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c < 0x100) return c >= 0xC0 && c <= 0xDE && c != 0xD7 ? c + 32 : c;
    if (c < 0x180) {                    // Latin Extended-A: pairs, with two odd runs
        if (c == 0x130) return 'i';
        if (c == 0x178) return 0xFF;
        if (c == 0x138 || c == 0x149 || c == 0x17F) return c;
        bool odd = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
        return odd ? c + (c & 1) : c | 1;
    }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;      // Greek
    if (c >= 0x410 && c <= 0x42F) return c + 32;                    // Cyrillic
    if (c >= 0x400 && c <= 0x40F) return c + 80;                    // Ukrainian and others
    if ((c >= 0x460 && c <= 0x481) || (c >= 0x48A && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F))
        return c | 1;
    return c;
}

std::string numberText(double value)
{
    char text[40];
    if (!std::isfinite(value)) return "0";
    if (value == std::floor(value) && std::fabs(value) < 9007199254740992.0) {
        std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(value));
        return text;
    }
    for (int digits = 6; digits <= 17; digits++) {
        std::snprintf(text, sizeof(text), "%.*g", digits, value);
        if (std::strtod(text, nullptr) == value) break;
    }
    return text;
}

}  // namespace detail

using detail::decodeUtf8;

namespace {

bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool isDigit(uint32_t c) { return c >= '0' && c <= '9'; }

// Unaccented letters of U+00C0..U+017F, so that "é" sorts next to "e".
const char latinBase[] =
    "aaaaaaaceeeeiiiidnooooo*ouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooo"
    "rrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
static_assert(sizeof(latinBase) == 0x180 - 0xC0 + 1);

// Position in an alphabetical list.  Code points order the basic letters; the
// Ukrainian ones that live elsewhere in Unicode go after their neighbours.
uint32_t collate(uint32_t code)
{
    uint32_t c = detail::lowerCode(code);
    if (c >= 0xC0 && c < 0x180) return static_cast<uint32_t>(latinBase[c - 0xC0]) * 4 + 1;
    switch (c) {
    case 0x491: return 0x433 * 4 + 1;           // ґ after г
    case 0x454: return 0x435 * 4 + 1;           // є after е
    case 0x451: return 0x435 * 4 + 2;           // ё
    case 0x456: return 0x438 * 4 + 1;           // і after и
    case 0x457: return 0x438 * 4 + 2;           // ї
    default: return c * 4;
    }
}

}  // namespace

std::string format(const char* fmt, ...)
{
    char small[256];
    va_list args, again;
    va_start(args, fmt);
    va_copy(again, args);
    int n = std::vsnprintf(small, sizeof(small), fmt, args);
    va_end(args);
    std::string out;
    if (n >= 0 && static_cast<size_t>(n) < sizeof(small)) {
        out.assign(small, static_cast<size_t>(n));
    } else if (n > 0) {
        out.resize(static_cast<size_t>(n) + 1);
        std::vsnprintf(out.data(), out.size(), fmt, again);
        out.resize(static_cast<size_t>(n));
    }
    va_end(again);
    return out;
}

std::vector<std::string> split(std::string_view text, char separator, bool keepEmpty)
{
    std::vector<std::string> parts;
    for (size_t start = 0; start <= text.size();) {
        size_t end = std::min(text.find(separator, start), text.size());
        if (keepEmpty || end > start) parts.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}

std::string join(const std::vector<std::string>& parts, std::string_view separator)
{
    std::string out;
    for (size_t i = 0; i < parts.size(); i++) {
        if (i) out.append(separator);
        out.append(parts[i]);
    }
    return out;
}

std::string trim(std::string_view text)
{
    while (!text.empty() && isBlank(text.front())) text.remove_prefix(1);
    while (!text.empty() && isBlank(text.back())) text.remove_suffix(1);
    return std::string(text);
}

bool startsWith(std::string_view text, std::string_view prefix)
{
    return text.substr(0, prefix.size()) == prefix;
}
bool endsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}
bool contains(std::string_view text, std::string_view part)
{
    return text.find(part) != std::string_view::npos;
}

std::string replaceAll(std::string text, std::string_view from, std::string_view to)
{
    if (from.empty()) return text;
    std::string out;
    size_t start = 0;
    for (size_t at; (at = text.find(from, start)) != std::string::npos; start = at + from.size())
        out.append(text, start, at - start).append(to);
    if (!start) return text;
    return out.append(text, start, std::string::npos);
}

std::string lower(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        size_t start = i;
        uint32_t c = decodeUtf8(text, &i), l = detail::lowerCode(c);
        if (l == c) out.append(text.substr(start, i - start));      // keeps malformed bytes
        else detail::appendUtf8(&out, l);
    }
    return out;
}

bool matches(std::string_view text, std::string_view query)
{
    return query.empty() || contains(lower(text), lower(query));
}

int naturalCompare(std::string_view a, std::string_view b)
{
    size_t i = 0, k = 0;
    while (i < a.size() && k < b.size()) {
        if (isDigit(static_cast<unsigned char>(a[i])) && isDigit(static_cast<unsigned char>(b[k]))) {
            // Runs of digits by value: without leading zeros the longer is larger.
            auto run = [](std::string_view s, size_t* at) {
                while (*at < s.size() && s[*at] == '0') ++*at;
                size_t start = *at;
                while (*at < s.size() && isDigit(static_cast<unsigned char>(s[*at]))) ++*at;
                return s.substr(start, *at - start);
            };
            std::string_view x = run(a, &i), y = run(b, &k);
            if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
            if (int c = x.compare(y)) return c < 0 ? -1 : 1;
            continue;
        }
        uint32_t x = collate(decodeUtf8(a, &i)), y = collate(decodeUtf8(b, &k));
        if (x != y) return x < y ? -1 : 1;
    }
    if (i < a.size()) return 1;
    if (k < b.size()) return -1;
    int c = a.compare(b);               // "A" and "a", "1" and "01": any fixed order
    return c < 0 ? -1 : c > 0;
}

size_t utf8Length(std::string_view text)
{
    size_t n = 0;
    for (size_t i = 0; i < text.size(); n++) decodeUtf8(text, &i);
    return n;
}

bool utf8Valid(std::string_view text)
{
    for (size_t i = 0; i < text.size();) {
        size_t start = i;
        if (decodeUtf8(text, &i) == 0xFFFD && text.substr(start, i - start) != "\xEF\xBF\xBD") return false;
    }
    return true;
}

bool parseInt(std::string_view text, int64_t* out)
{
    bool negative = !text.empty() && text[0] == '-';
    if (!text.empty() && (text[0] == '-' || text[0] == '+')) text.remove_prefix(1);
    if (text.empty()) return false;
    uint64_t value = 0, limit = static_cast<uint64_t>(INT64_MAX) + negative;
    for (char c : text) {
        if (!isDigit(static_cast<unsigned char>(c))) return false;
        unsigned digit = static_cast<unsigned>(c - '0');
        if (value > (limit - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *out = static_cast<int64_t>(negative ? 0 - value : value);
    return true;
}

bool parseDouble(std::string_view text, double* out)
{
    if (text.empty() || text.size() > 400) return false;
    bool digits = false;
    for (char c : text) {               // rules out "inf", "nan" and hexadecimal
        if (isDigit(static_cast<unsigned char>(c))) digits = true;
        else if (!std::strchr("+-.eE", c)) return false;
    }
    if (!digits) return false;
    std::string copy(text);
    char* end = nullptr;
    double value = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(value)) return false;
    *out = value;
    return true;
}

std::string humanSize(uint64_t bytes)
{
    if (bytes < 1024) return trn("%d byte|%d bytes", static_cast<int64_t>(bytes));
    static const char* const units[] = {"KB", "MB", "GB", "TB", "PB", "EB"};
    // Tenths, rounded, moving on as soon as "1024 KB" would appear.
    double value = static_cast<double>(bytes) / 1024;
    size_t unit = 0;
    while (value >= 1023.5 && unit < 5) value /= 1024, unit++;
    long long tenths = static_cast<long long>(value * 10 + 0.5);
    std::string number = value >= 99.95 || tenths % 10 == 0
                             ? format("%lld", static_cast<long long>(value + 0.5))
                             : format("%lld%s%lld", tenths / 10, language() == "uk" ? "," : ".", tenths % 10);
    return number + " " + tr(units[unit]);
}

std::string percentEncode(std::string_view text, std::string_view keep)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string out;
    for (char c : text) {
        auto u = static_cast<unsigned char>(c);
        bool plain = isDigit(u) || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || c == '-' ||
                     c == '_' || c == '.' || c == '~' || keep.find(c) != std::string_view::npos;
        if (plain) out.push_back(c);
        else out.append({'%', digits[u >> 4], digits[u & 15]});
    }
    return out;
}

std::string percentDecode(std::string_view text)
{
    auto value = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
             : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        int high = text[i] == '%' && i + 2 < text.size() ? value(text[i + 1]) : -1;
        int low = high >= 0 ? value(text[i + 2]) : -1;
        if (low >= 0) out.push_back(static_cast<char>(high * 16 + low)), i += 2;
        else out.push_back(text[i]);
    }
    return out;
}

std::string hex(const void* data, size_t size)
{
    static const char digits[] = "0123456789abcdef";
    auto p = static_cast<const unsigned char*>(data);
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; i++) out.append({digits[p[i] >> 4], digits[p[i] & 15]});
    return out;
}

void wipe(std::string* text)
{
    text->resize(text->capacity());     // short strings live inside the object
    explicit_bzero(text->data(), text->size());
    text->clear();
}

}  // namespace base
