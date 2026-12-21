// URLs: RFC 3986 with the tolerance browsers need, and international host
// names (Punycode, RFC 3492).
#include "internal.h"

#include <cstring>

namespace http {
using namespace detail;

namespace {

bool isHex(char c) { return isDigit(c) || (lower(c) >= 'a' && lower(c) <= 'f'); }
int hexValue(char c) { return isDigit(c) ? c - '0' : lower(c) - 'a' + 10; }
bool isWeb(std::string_view scheme) { return scheme == "http" || scheme == "https"; }

// Encodes what must not appear in the part; existing "%XX" stay.
std::string encode(std::string_view text, const char* extra) {
    static const char digits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        unsigned char u = (unsigned char)c;
        if (u <= 0x20 || u >= 0x7f || strchr("\"<>", c) || strchr(extra, c)) {
            out += '%';
            out += digits[u >> 4];
            out += digits[u & 15];
        } else {
            out += c;
        }
    }
    return out;
}
std::string encodePath(std::string_view text) { return encode(text, "`{}^|\\"); }

// RFC 3986, 5.2.4
std::string removeDotSegments(std::string_view in) {
    std::string out;
    while (!in.empty()) {
        if (in.starts_with("../")) in.remove_prefix(3);
        else if (in.starts_with("./")) in.remove_prefix(2);
        else if (in.starts_with("/./")) in.remove_prefix(2);
        else if (in == "/.") in = "/";
        else if (in.starts_with("/../") || in == "/..") {
            size_t slash = out.rfind('/');
            out.resize(slash == std::string::npos ? 0 : slash);
            if (in.size() == 3) in = "/";
            else in.remove_prefix(3);
        } else if (in == "." || in == "..") {
            break;
        } else {
            size_t next = in.find('/', 1);
            if (next == std::string_view::npos) next = in.size();
            out.append(in.data(), next);
            in.remove_prefix(next);
        }
    }
    return out;
}

// --- host names -----------------------------------------------------------------
bool decodeUtf8(std::string_view text, std::vector<uint32_t>* out) {
    for (size_t i = 0; i < text.size();) {
        uint32_t c = (unsigned char)text[i++];
        int more = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2
                 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
        if (more < 0 || text.size() - i < (size_t)more) return false;
        if (more) c &= 0x3fu >> more;
        for (int k = 0; k < more; k++, i++) {
            if (((unsigned char)text[i] & 0xc0) != 0x80) return false;
            c = c << 6 | ((unsigned char)text[i] & 0x3f);
        }
        if ((more == 2 && (c < 0x800 || (c >= 0xd800 && c < 0xe000))) ||
            (more == 3 && (c < 0x10000 || c > 0x10ffff)))
            return false;
        out->push_back(c);
    }
    return true;
}

// The part of the IDNA mapping that matters in practice: lower case for Latin,
// Greek, Cyrillic and Armenian, full-width forms, ideographic full stops.
// 0 = not allowed.  Decomposed accents are refused, because without Unicode
// normalisation they would silently name a different host.
uint32_t mapHostChar(uint32_t c) {
    if (c < 0x80) return (uint32_t)lower((char)c);
    if (c == 0x3002 || c == 0xff0e || c == 0xff61) return '.';
    if (c >= 0xff01 && c <= 0xff5e) return mapHostChar(c - 0xff01 + 0x21);
    if (c < 0xa1 || c == 0xad || (c >= 0x300 && c < 0x370) || (c >= 0x2000 && c < 0x2070) ||
        (c >= 0xe000 && c < 0xf900) || (c >= 0xfe00 && c < 0xfe10) || (c >= 0xfff0 && c < 0x10000) ||
        c >= 0xe0000 || c == 0x3000 || c == 0xfeff)
        return 0;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) return c + 32;
    if ((c >= 0x100 && c < 0x130) || (c >= 0x132 && c < 0x138) || (c >= 0x14a && c < 0x178) ||
        (c >= 0x1de && c < 0x1f0) || (c >= 0x1f8 && c < 0x220) || (c >= 0x222 && c < 0x234) ||
        (c >= 0x460 && c < 0x482) || (c >= 0x48a && c < 0x4c0) || (c >= 0x4d0 && c < 0x530) ||
        (c >= 0x1e00 && c < 0x1e96) || (c >= 0x1ea0 && c < 0x1f00))
        return c | 1;
    if (c == 0x130) return 0;
    if (c == 0x178) return 0xff;
    if ((c >= 0x139 && c < 0x149) || (c >= 0x179 && c < 0x17f) || (c >= 0x1cd && c < 0x1dd) ||
        (c >= 0x4c1 && c < 0x4cf))
        return c + (c & 1);
    if (c == 0x386) return 0x3ac;
    if (c >= 0x388 && c <= 0x38a) return c + 37;
    if (c == 0x38c) return 0x3cc;
    if (c == 0x38e || c == 0x38f) return c + 63;
    if (c >= 0x391 && c <= 0x3ab && c != 0x3a2) return c + 32;
    if (c >= 0x400 && c < 0x410) return c + 80;
    if (c >= 0x410 && c < 0x430) return c + 32;
    if (c >= 0x531 && c <= 0x556) return c + 48;
    return c;
}

// RFC 3492, 6.3
bool punycode(const std::vector<uint32_t>& label, std::string* out) {
    auto adapt = [](uint32_t delta, uint32_t points, bool first) {
        delta = first ? delta / 700 : delta / 2;
        delta += delta / points;
        uint32_t k = 0;
        for (; delta > 455; k += 36) delta /= 35;
        return k + 36 * delta / (delta + 38);
    };
    auto digit = [](uint32_t d) { return char(d < 26 ? 'a' + d : '0' + d - 26); };
    if (label.size() > 63) return false;
    *out = "xn--";
    uint32_t handled = 0;
    for (uint32_t c : label)
        if (c < 0x80) *out += (char)c, handled++;
    const uint32_t basic = handled;
    if (basic) *out += '-';
    uint32_t n = 128, delta = 0, bias = 72;
    while (handled < label.size()) {
        uint32_t next = 0x7fffffff;
        for (uint32_t c : label)
            if (c >= n && c < next) next = c;
        // At most 0x10ffff * 64: no overflow.
        delta += (next - n) * (handled + 1);
        n = next;
        for (uint32_t c : label) {
            if (c < n) delta++;
            if (c != n) continue;
            uint32_t q = delta;
            for (uint32_t k = 36;; k += 36) {
                uint32_t t = k <= bias ? 1 : k >= bias + 26 ? 26 : k - bias;
                if (q < t) break;
                *out += digit(t + (q - t) % (36 - t));
                q = (q - t) / (36 - t);
            }
            *out += digit(q);
            bias = adapt(delta, handled + 1, handled == basic);
            delta = 0;
            handled++;
        }
        delta++;
        n++;
    }
    return true;
}

// "a.b.c.d", nothing else: names such as "0x7f.1" are no host names either.
bool isDottedQuad(std::string_view host) {
    int parts = 0;
    while (parts < 4) {
        std::string_view part = cut(&host, '.');
        uint64_t value;
        if (part.size() > 3 || !parseNumber(part, &value) || value > 255 ||
            (part.size() > 1 && part[0] == '0'))
            return false;
        parts++;
        if (!host.data()) break;
    }
    return parts == 4 && !host.data();
}

bool normalHost(std::string_view text, std::string* out) {
    if (text.size() > 1 && text[0] == '[') {            // IPv6, only checked for form
        if (text.back() != ']') return false;
        for (char c : text.substr(1, text.size() - 2))
            if (!isHex(c) && c != ':' && c != '.') return false;
        *out = lowerCase(text);
        return true;
    }
    std::string raw;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '%') {
            if (text.size() - i < 3 || !isHex(text[i + 1]) || !isHex(text[i + 2])) return false;
            raw += char(hexValue(text[i + 1]) << 4 | hexValue(text[i + 2]));
            i += 2;
        } else {
            raw += text[i];
        }
    }
    std::vector<uint32_t> points, label;
    if (raw.size() > 1024 || !decodeUtf8(raw, &points)) return false;
    std::string host, last;
    points.push_back('.');
    for (size_t i = 0; i < points.size(); i++) {
        uint32_t c = mapHostChar(points[i]);
        if (c == 0) return false;
        if (c != '.') {
            if (c < 0x80 && !isAlpha((char)c) && !isDigit((char)c) && c != '-' && c != '_') return false;
            label.push_back(c);
            continue;
        }
        bool end = i + 1 == points.size(), ascii = true;
        if (label.empty()) {
            if (end && !host.empty()) break;            // "example.org." = fully qualified
            return false;
        }
        for (uint32_t p : label) ascii &= p < 0x80;
        last.clear();
        if (ascii) for (uint32_t p : label) last += (char)p;
        else if (!punycode(label, &last)) return false;
        if (last.size() > 63) return false;
        host += last;
        if (!end) host += '.';
        label.clear();
    }
    if (host.empty() || host.size() > 254) return false;
    bool numeric = isDigit(last[0]);
    for (char c : last) numeric &= isDigit(c) || (last.starts_with("0x") && isHex(c)) || c == 'x';
    if (numeric && !isDottedQuad(host)) return false;
    *out = host;
    return true;
}

// Splits "scheme:rest"; false when there is no scheme.
bool splitScheme(std::string_view text, std::string* scheme, std::string_view* rest) {
    size_t colon = 0;
    while (colon < text.size() && (isAlpha(text[colon]) || (colon && (isDigit(text[colon]) ||
           text[colon] == '+' || text[colon] == '-' || text[colon] == '.'))))
        colon++;
    if (colon == 0 || colon >= text.size() || text[colon] != ':') return false;
    *scheme = lowerCase(text.substr(0, colon));
    *rest = text.substr(colon + 1);
    return true;
}

// Browsers ignore surrounding blanks and line breaks inside a URL.
std::string clean(std::string_view text) {
    while (!text.empty() && (unsigned char)text.front() <= ' ') text.remove_prefix(1);
    while (!text.empty() && (unsigned char)text.back() <= ' ') text.remove_suffix(1);
    std::string out;
    for (char c : text)
        if (c != '\t' && c != '\r' && c != '\n') out += c;
    return out;
}
void backslashes(std::string* text) {
    for (char& c : *text) {
        if (c == '?' || c == '#') break;
        if (c == '\\') c = '/';
    }
}

struct Parts {
    std::string_view path, query, fragment;
    bool hasQuery = false;
};
Parts split(std::string_view text) {
    Parts p;
    size_t hash = text.find('#');
    if (hash != std::string_view::npos) {
        p.fragment = text.substr(hash + 1);
        text = text.substr(0, hash);
    }
    size_t question = text.find('?');
    if (question != std::string_view::npos) {
        p.query = text.substr(question + 1);
        p.hasQuery = true;
        text = text.substr(0, question);
    }
    p.path = text;
    return p;
}

}  // namespace

bool Url::parse(std::string_view input, Url* out) {
    Url url;
    std::string_view rest;
    std::string text = clean(input);
    if (!splitScheme(text, &url.scheme, &rest)) return false;
    const bool web = isWeb(url.scheme);
    std::string body(rest);
    if (web) backslashes(&body);
    Parts parts = split(body);
    std::string_view path = parts.path;
    if (path.starts_with("//")) {
        path.remove_prefix(2);
        size_t slash = path.find('/');
        std::string_view authority = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view() : path.substr(slash);
        size_t at = authority.rfind('@');
        if (at != std::string_view::npos) authority.remove_prefix(at + 1);
        size_t colon = authority.rfind(':'), bracket = authority.rfind(']');
        if (colon != std::string_view::npos && (bracket == std::string_view::npos || colon > bracket)) {
            std::string_view digits = authority.substr(colon + 1);
            uint64_t number = 0;
            if (!digits.empty() && (!parseNumber(digits, &number) || number == 0 || number > 65535))
                return false;
            url.port = (int)number;
            authority = authority.substr(0, colon);
        }
        if (url.port == 80 && url.scheme == "http") url.port = 0;
        if (url.port == 443 && url.scheme == "https") url.port = 0;
        if (authority.empty() ? web : !normalHost(authority, &url.host)) return false;
        url.path = encodePath(removeDotSegments(path));
        if (url.path.empty()) url.path = "/";
    } else {
        if (web) return false;
        url.path = encode(path.starts_with("/") ? removeDotSegments(path) : std::string(path), "");
    }
    url.query = encode(parts.query, web ? "'" : "");
    url.fragment = encode(parts.fragment, "`");
    *out = url;
    return true;
}

Url Url::resolve(std::string_view input) const {
    Url invalid;
    std::string text = clean(input), other;
    std::string_view rest = text;
    if (splitScheme(text, &other, &rest)) {
        // "http:page" is relative (RFC 3986, 5.4.2: for old documents).
        if (other != scheme || !isWeb(scheme) || rest.starts_with("//") || rest.starts_with("\\")) {
            Url url;
            return parse(text, &url) ? url : invalid;
        }
        text = std::string(rest);
    }
    if (isWeb(scheme)) backslashes(&text);
    if (text.starts_with("//")) {
        Url url;
        return parse(scheme + ":" + text, &url) ? url : invalid;
    }
    Parts parts = split(text);
    Url url = *this;
    url.fragment = encode(parts.fragment, "`");
    if (parts.path.empty()) {
        if (parts.hasQuery) url.query = encode(parts.query, isWeb(scheme) ? "'" : "");
        return url;
    }
    if (!path.starts_with("/")) return invalid;         // "mailto:…", "about:…"
    if (parts.path[0] == '/') {
        url.path = encodePath(removeDotSegments(parts.path));
    } else {
        std::string merged = path.substr(0, path.rfind('/') + 1);
        merged += parts.path;
        url.path = encodePath(removeDotSegments(merged));
    }
    url.query = encode(parts.query, isWeb(scheme) ? "'" : "");
    return url;
}

std::string Url::str(bool withFragment) const {
    std::string out = scheme + ":";
    // "file:///x" needs the empty authority; so does a path starting with "//".
    if (!host.empty() || scheme == "file" || path.starts_with("//")) {
        out += "//" + host;
        if (port) out += ":" + std::to_string(port);
    }
    out += path;
    if (!query.empty()) out += "?" + query;
    if (withFragment && !fragment.empty()) out += "#" + fragment;
    return out;
}

}  // namespace http
