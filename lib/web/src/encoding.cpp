#include "encoding.h"

namespace web {

#include "tables.inc"

static const int kWindows1252 = 2;      // index in kSingleByte
static const int kWindows1251 = 1;
static const int kKoi8u = 22;

const char* Encoding::name() const {
    switch (kind) {
    case Utf8: return "UTF-8";
    case Utf16LE: return "UTF-16LE";
    case Utf16BE: return "UTF-16BE";
    default: return kSingleByteNames[table];
    }
}

bool findEncoding(sv label, Encoding* out) {
    std::string l = lowerAscii(trimSpace(label));
    static const char* const kUtf8[] = {"utf-8", "utf8", "unicode-1-1-utf-8", "unicode11utf8",
                                        "unicode20utf8", "x-unicode20utf8"};
    for (const char* name : kUtf8)
        if (l == name) { *out = {Encoding::Utf8, 0}; return true; }
    if (l == "utf-16le" || l == "utf-16" || l == "ucs-2" || l == "unicode" || l == "csunicode" ||
        l == "iso-10646-ucs-2" || l == "unicodefeff") {
        *out = {Encoding::Utf16LE, 0};
        return true;
    }
    if (l == "utf-16be" || l == "unicodefffe") { *out = {Encoding::Utf16BE, 0}; return true; }
    for (const auto& entry : kSingleByteLabels)
        if (l == entry.label) { *out = {Encoding::SingleByte, uint8_t(entry.index)}; return true; }
    return false;
}

bool encodingFromMetaContent(sv s, Encoding* out) {
    size_t pos = 0;
    for (;;) {
        // find "charset" followed by optional space and '='
        size_t found = std::string::npos;
        for (size_t i = pos; i + 7 <= s.size(); i++)
            if (equalsIgnoreCase(s.substr(i, 7), "charset")) { found = i; break; }
        if (found == std::string::npos) return false;
        pos = found + 7;
        while (pos < s.size() && isSpace(s[pos])) pos++;
        if (pos < s.size() && s[pos] == '=') break;
    }
    pos++;
    while (pos < s.size() && isSpace(s[pos])) pos++;
    if (pos >= s.size()) return false;
    if (s[pos] == '"' || s[pos] == '\'') {
        size_t end = s.find(s[pos], pos + 1);
        if (end == std::string::npos) return false;
        return findEncoding(s.substr(pos + 1, end - pos - 1), out);
    }
    size_t end = pos;
    while (end < s.size() && !isSpace(s[end]) && s[end] != ';') end++;
    return findEncoding(s.substr(pos, end - pos), out);
}

bool encodingFromContentType(sv contentType, Encoding* out) {
    return encodingFromMetaContent(contentType, out);
}

size_t sniffBom(sv b, Encoding* out) {
    if (b.size() >= 3 && b[0] == '\xEF' && b[1] == '\xBB' && b[2] == '\xBF') {
        *out = {Encoding::Utf8, 0};
        return 3;
    }
    if (b.size() >= 2 && b[0] == '\xFE' && b[1] == '\xFF') { *out = {Encoding::Utf16BE, 0}; return 2; }
    if (b.size() >= 2 && b[0] == '\xFF' && b[1] == '\xFE') { *out = {Encoding::Utf16LE, 0}; return 2; }
    return 0;
}

namespace {
// "Get an attribute" of the prescan algorithm.  Returns false at the end of
// the tag.
bool prescanAttribute(sv b, size_t& i, std::string& name, std::string& value) {
    name.clear();
    value.clear();
    while (i < b.size() && (isSpace(b[i]) || b[i] == '/')) i++;
    if (i >= b.size() || b[i] == '>') return false;
    for (; i < b.size(); i++) {
        char c = b[i];
        if (c == '=' && !name.empty()) break;
        if (isSpace(c)) break;
        if (c == '/' || c == '>') return true;
        name += lowerChar(c);
    }
    while (i < b.size() && isSpace(b[i])) i++;
    if (i >= b.size() || b[i] != '=') return true;
    i++;
    while (i < b.size() && isSpace(b[i])) i++;
    if (i >= b.size()) return true;
    char q = b[i];
    if (q == '"' || q == '\'') {
        for (i++; i < b.size() && b[i] != q; i++) value += lowerChar(b[i]);
        if (i < b.size()) i++;
        return true;
    }
    if (q == '>') return true;
    for (; i < b.size() && !isSpace(b[i]) && b[i] != '>'; i++) value += lowerChar(b[i]);
    return true;
}
}  // namespace

bool prescanMeta(sv b, Encoding* out) {
    size_t i = 0;
    std::string name, value;
    while (i < b.size()) {
        if (b[i] != '<') { i++; continue; }
        sv rest = b.substr(i);
        if (rest.substr(0, 4) == "<!--") {
            size_t end = b.find("-->", i + 2);
            if (end == std::string::npos) return false;
            i = end + 3;
        } else if (rest.size() >= 6 && equalsIgnoreCase(rest.substr(0, 5), "<meta") &&
                   (isSpace(rest[5]) || rest[5] == '/')) {
            i += 6;
            bool gotPragma = false, haveCharset = false, needPragma = false, haveNeed = false;
            Encoding charset;
            bool seenHttpEquiv = false, seenContent = false, seenCharset = false;
            while (prescanAttribute(b, i, name, value)) {
                if (name == "http-equiv" && !seenHttpEquiv) {
                    seenHttpEquiv = true;
                    if (value == "content-type") gotPragma = true;
                } else if (name == "content" && !seenContent) {
                    seenContent = true;
                    if (!haveCharset && encodingFromMetaContent(value, &charset)) {
                        haveCharset = true;
                        needPragma = true;
                        haveNeed = true;
                    }
                } else if (name == "charset" && !seenCharset) {
                    seenCharset = true;
                    haveCharset = findEncoding(value, &charset);
                    needPragma = false;
                    haveNeed = true;
                }
            }
            if (!haveNeed || (needPragma && !gotPragma) || !haveCharset) continue;
            // A page that is readable as ASCII cannot be UTF-16.
            if (charset.kind == Encoding::Utf16LE || charset.kind == Encoding::Utf16BE)
                charset = {Encoding::Utf8, 0};
            *out = charset;
            return true;
        } else if (rest.size() >= 2 && (isAlpha(rest[1]) || (rest[1] == '/' && rest.size() >= 3 &&
                                                              isAlpha(rest[2])))) {
            while (i < b.size() && !isSpace(b[i]) && b[i] != '>') i++;
            while (prescanAttribute(b, i, name, value)) {}
        } else if (rest.size() >= 2 && (rest[1] == '!' || rest[1] == '/' || rest[1] == '?')) {
            size_t end = b.find('>', i);
            if (end == std::string::npos) return false;
            i = end + 1;
        } else {
            i++;
        }
    }
    return false;
}

Encoding guessEncoding(sv b) {
    bool utf8 = true;
    size_t high = 0, paired = 0, win = 0, koi = 0;
    const char* p = b.data();
    const char* end = p + b.size();
    while (p < end) {
        int n;
        uint32_t cp = decodeUtf8(p, end, &n);
        if (cp == 0xFFFD) {
            bool literal = end - p >= 3 && p[0] == '\xEF' && p[1] == '\xBF' && p[2] == '\xBD';
            // A sequence cut off by the end of the sample is not an error.
            bool truncated = end - p < 4 && static_cast<unsigned char>(*p) >= 0xC2;
            for (const char* q = p + 1; q < end && truncated; q++)
                truncated = isUtf8Continuation(*q);
            if (literal) n = 3;
            else if (!truncated) { utf8 = false; break; }
            else break;
        }
        p += n ? n : 1;
    }
    if (utf8) return {Encoding::Utf8, 0};
    for (size_t i = 0; i < b.size(); i++) {
        unsigned char c = static_cast<unsigned char>(b[i]);
        if (c < 0x80) continue;
        high++;
        bool neighbour = (i > 0 && static_cast<unsigned char>(b[i - 1]) >= 0x80) ||
                         (i + 1 < b.size() && static_cast<unsigned char>(b[i + 1]) >= 0x80);
        if (neighbour) paired++;
        // Lower case letters dominate ordinary text; they sit in different
        // halves of the two Cyrillic code pages.
        if (c >= 0xE0) win++;
        else if (c >= 0xC0) koi++;
    }
    // Western European text has isolated accented letters; Cyrillic text has
    // whole words of high bytes.
    if (high >= 8 && paired * 10 >= high * 7)
        return {Encoding::SingleByte, uint8_t(koi > win * 2 ? kKoi8u : kWindows1251)};
    return {Encoding::SingleByte, uint8_t(kWindows1252)};
}

void Decoder::decode(const char* data, size_t size, bool last, std::string& out) {
    out.reserve(out.size() + size + 8);
    if (enc_.kind == Encoding::SingleByte) {
        const uint16_t* table = kSingleByte[enc_.table];
        for (size_t i = 0; i < size; i++) {
            unsigned char c = static_cast<unsigned char>(data[i]);
            if (c < 0x80) out += char(c);
            else appendUtf8(out, table[c - 0x80]);
        }
        return;
    }
    if (enc_.kind == Encoding::Utf8) {
        size_t i = 0;
        // Finish a sequence that was split between two calls.
        while (npending_ > 0 && i < size) {
            int need = utf8Length(static_cast<unsigned char>(pending_[0]));
            if (!isUtf8Continuation(data[i]) || npending_ >= need) break;
            pending_[npending_++] = data[i++];
            if (npending_ == need) break;
        }
        if (npending_ > 0) {
            int need = utf8Length(static_cast<unsigned char>(pending_[0]));
            if (npending_ == need || i < size || last) {
                const char* p = pending_;
                const char* e = pending_ + npending_;
                while (p < e) {
                    int n;
                    appendUtf8(out, decodeUtf8(p, e, &n));
                    p += n;
                }
                npending_ = 0;
            }
        }
        const char* p = data + i;
        const char* end = data + size;
        while (p < end) {
            unsigned char c = static_cast<unsigned char>(*p);
            if (c < 0x80) {
                const char* start = p;
                while (p < end && static_cast<unsigned char>(*p) < 0x80) p++;
                out.append(start, size_t(p - start));
                continue;
            }
            int need = utf8Length(c);
            if (c >= 0xC2 && c <= 0xF4 && end - p < need && !last) {
                bool ok = true;
                for (const char* q = p + 1; q < end; q++) ok = ok && isUtf8Continuation(*q);
                if (ok) {
                    npending_ = int(end - p);
                    memcpy(pending_, p, size_t(npending_));
                    break;
                }
            }
            int n;
            uint32_t cp = decodeUtf8(p, end, &n);
            appendUtf8(out, cp);
            p += n;
        }
        return;
    }
    // UTF-16
    bool le = enc_.kind == Encoding::Utf16LE;
    size_t i = 0;
    auto unit = [&](unsigned char a, unsigned char b) {
        uint32_t u = le ? uint32_t(a | b << 8) : uint32_t(a << 8 | b);
        if (highSurrogate_) {
            if (u >= 0xDC00 && u <= 0xDFFF) {
                appendUtf8(out, 0x10000 + ((highSurrogate_ - 0xD800) << 10) + (u - 0xDC00));
                highSurrogate_ = 0;
                return;
            }
            appendUtf8(out, 0xFFFD);
            highSurrogate_ = 0;
        }
        if (u >= 0xD800 && u <= 0xDBFF) highSurrogate_ = u;
        else if (u >= 0xDC00 && u <= 0xDFFF) appendUtf8(out, 0xFFFD);
        else appendUtf8(out, u);
    };
    if (npending_ == 1 && size > 0) {
        unit(static_cast<unsigned char>(pending_[0]), static_cast<unsigned char>(data[0]));
        npending_ = 0;
        i = 1;
    }
    for (; i + 1 < size; i += 2)
        unit(static_cast<unsigned char>(data[i]), static_cast<unsigned char>(data[i + 1]));
    if (i < size) {
        pending_[0] = data[i];
        npending_ = 1;
    }
    if (last && (npending_ || highSurrogate_)) {
        appendUtf8(out, 0xFFFD);
        npending_ = 0;
        highSurrogate_ = 0;
    }
}

std::string decodeAll(sv bytes, Encoding e) {
    Decoder d(e);
    std::string out;
    d.decode(bytes.data(), bytes.size(), true, out);
    return out;
}

std::string encodeText(sv utf8, Encoding e) {
    if (e.kind != Encoding::SingleByte) return std::string(utf8);  // forms never submit UTF-16
    const uint16_t* table = kSingleByte[e.table];
    std::string out;
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    while (p < end) {
        int n;
        uint32_t cp = decodeUtf8(p, end, &n);
        p += n;
        if (cp < 0x80) { out += char(cp); continue; }
        int found = -1;
        for (int i = 0; i < 128 && found < 0; i++)
            if (table[i] == cp && cp != 0xFFFD) found = i;
        if (found >= 0) out += char(0x80 + found);
        else out += "&#" + std::to_string(cp) + ";";
    }
    return out;
}

// --- Named character references (used by the HTML tokenizer) ----------------

// Looks up `name` (without '&' and ';').  Returns the number of code points
// (0 = unknown); *legacy tells whether the name is valid without a semicolon.
int lookupEntity(sv name, uint32_t cps[2], bool* legacy) {
    int lo = 0, hi = kEntityCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int cmp = name.compare(kEntityNames + kEntityOffsets[mid]);
        if (cmp == 0) {
            uint32_t code = kEntityCodes[mid];
            cps[0] = code & 0x1FFFFF;
            *legacy = (code >> 21) & 1;
            uint32_t second = code >> 22;
            cps[1] = second ? kEntitySecond[second] : 0;
            return second ? 2 : 1;
        }
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return 0;
}

}  // namespace web

namespace web {
// Numeric character references: the replacements required by the standard.
uint32_t fixNumericReference(uint32_t v) {
    if (v == 0 || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return 0xFFFD;
    if (v >= 0x80 && v <= 0x9F) return kSingleByte[kWindows1252][v - 0x80];
    return v;
}
}  // namespace web
