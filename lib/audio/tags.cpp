#include "tags.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace audio {

namespace {

constexpr size_t kMaxText = 64 << 10;

void appendUtf8(std::string* out, uint32_t c)
{
    if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
    if (c > 0x10ffff) c = 0xfffd;
    if (c < 0x80) {
        *out += char(c);
    } else if (c < 0x800) {
        *out += char(0xc0 | c >> 6);
        *out += char(0x80 | (c & 63));
    } else if (c < 0x10000) {
        *out += char(0xe0 | c >> 12);
        *out += char(0x80 | (c >> 6 & 63));
        *out += char(0x80 | (c & 63));
    } else {
        *out += char(0xf0 | c >> 18);
        *out += char(0x80 | (c >> 12 & 63));
        *out += char(0x80 | (c >> 6 & 63));
        *out += char(0x80 | (c & 63));
    }
}

bool validUtf8(std::string_view s)
{
    for (size_t i = 0; i < s.size();) {
        uint8_t c = uint8_t(s[i]);
        size_t n = c < 0x80 ? 1 : c >= 0xc2 && c < 0xe0 ? 2 : c >= 0xe0 && c < 0xf0 ? 3
                 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (size_t k = 1; k < n; k++)
            if ((uint8_t(s[i + k]) & 0xc0) != 0x80) return false;
        if ((c == 0xe0 && uint8_t(s[i + 1]) < 0xa0) || (c == 0xed && uint8_t(s[i + 1]) > 0x9f) ||
            (c == 0xf0 && uint8_t(s[i + 1]) < 0x90) || (c == 0xf4 && uint8_t(s[i + 1]) > 0x8f))
            return false;
        i += n;
    }
    return true;
}

// Without control characters and surrounding blanks.
std::string clean(std::string s)
{
    for (char& c : s)
        if (uint8_t(c) < 32 || c == 127) c = ' ';
    size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string utf16(std::string_view s, bool big)
{
    std::string out;
    auto unit = [&](size_t i) {
        auto p = reinterpret_cast<const uint8_t*>(s.data() + i);
        return big ? be16(p) : le16(p);
    };
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        uint32_t c = unit(i);
        if (c == 0xfeff) continue;
        if (c >= 0xd800 && c < 0xdc00 && i + 3 < s.size()) {
            uint32_t low = unit(i + 2);
            if (low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            }
        }
        appendUtf8(&out, c);
    }
    return out;
}

// One string in an ID3 encoding, up to its terminator; *used = bytes consumed.
std::string id3String(int encoding, std::string_view s, size_t* used = nullptr)
{
    size_t end = s.size(), skip = 0;
    if (encoding == 1 || encoding == 2) {
        for (size_t i = 0; i + 1 < s.size(); i += 2) {
            if (s[i] || s[i + 1]) continue;
            end = i, skip = 2;
            break;
        }
    } else if (const void* zero = memchr(s.data(), 0, s.size())) {
        end = size_t(static_cast<const char*>(zero) - s.data()), skip = 1;
    }
    if (used) *used = end + skip;
    s = s.substr(0, std::min(end, kMaxText));
    if (encoding == 1) {
        bool big = s.size() >= 2 && uint8_t(s[0]) == 0xfe && uint8_t(s[1]) == 0xff;
        return clean(utf16(s, big));
    }
    if (encoding == 2) return clean(utf16(s, true));
    return clean(legacyText(s));        // files marked Latin-1 rarely tell the truth
}

void setOnce(std::string* field, std::string value)
{
    if (field->empty()) *field = std::move(value);
}

const char* const kGenres[] = {
    "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz",
    "Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno",
    "Industrial", "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno",
    "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical",
    "Instrumental", "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise",
    "Alternative Rock", "Bass", "Soul", "Punk", "Space", "Meditative", "Instrumental Pop",
    "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic",
    "Pop-Folk", "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40",
    "Christian Rap", "Pop/Funk", "Jungle", "Native American", "Cabaret", "New Wave",
    "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal", "Acid Punk", "Acid Jazz",
    "Polka", "Retro", "Musical", "Rock & Roll", "Hard Rock"};

// "(17)", "17" and "(17)Rock" are references to the ID3v1 list.
std::string genre(const std::string& s)
{
    const char* p = s.c_str();
    bool paren = *p == '(';
    char* end;
    unsigned long n = strtoul(p + paren, &end, 10);
    if (end == p + paren) return s;
    if (paren && *end == ')') end++;
    if (*end) return paren ? end : s;
    return n < sizeof(kGenres) / sizeof(*kGenres) ? kGenres[n] : "";
}

void id3Frame(const char* id, std::string_view body, Tags* t, bool v22)
{
    static const struct { const char *v22, *v23; std::string Tags::*field; } text[] = {
        {"TT2", "TIT2", &Tags::title},  {"TP1", "TPE1", &Tags::artist},
        {"TAL", "TALB", &Tags::album},  {"TP2", "TPE2", &Tags::albumArtist},
        {"TYE", "TYER", &Tags::date},   {"", "TDRC", &Tags::date},
        {"TCO", "TCON", &Tags::genre}};
    if (body.empty()) return;
    int encoding = uint8_t(body[0]);
    if (encoding > 3) return;
    std::string_view rest = body.substr(1);
    for (auto& e : text) {
        if (strcmp(id, v22 ? e.v22 : e.v23)) continue;
        std::string value = id3String(encoding, rest);
        setOnce(&(t->*e.field), e.field == &Tags::genre ? genre(value) : value);
        return;
    }
    size_t used;
    if (!strcmp(id, v22 ? "TRK" : "TRCK")) {
        if (!t->track) t->track = atoi(id3String(encoding, rest).c_str());
    } else if (!strcmp(id, v22 ? "COM" : "COMM")) {
        if (rest.size() < 3) return;
        std::string about = id3String(encoding, rest = rest.substr(3), &used);
        if (about.empty()) setOnce(&t->comment, id3String(encoding, rest.substr(used)));
    } else if (!strcmp(id, v22 ? "PIC" : "APIC")) {
        std::string mime;
        if (v22) {
            if (rest.size() < 3) return;
            mime = rest.substr(0, 3) == "PNG" ? "image/png" : "image/jpeg";
            rest = rest.substr(3);
        } else {
            mime = id3String(0, rest, &used);
            rest = rest.substr(used);
        }
        if (rest.empty()) return;
        int type = uint8_t(rest[0]);
        id3String(encoding, rest = rest.substr(1), &used);
        addPicture(type, mime, rest.substr(used), t);
    }
}

uint32_t syncsafe(const uint8_t* p)
{
    return uint32_t((p[0] & 127) << 21 | (p[1] & 127) << 14 | (p[2] & 127) << 7 | (p[3] & 127));
}

std::string removeUnsync(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        out += s[i];
        if (uint8_t(s[i]) == 0xff && i + 1 < s.size() && !s[i + 1]) i++;
    }
    return out;
}

}  // namespace

std::string legacyText(std::string_view s)
{
    if (validUtf8(s)) return std::string(s);
    // Old players wrote the Windows code page of their user.  Cyrillic words are
    // runs of high bytes, while Western text has single accented letters.
    static const uint16_t c1[32] = {        // Windows-1252, 0x80..0x9f
        0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160,
        0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
        0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
    static const uint16_t cyrillic[64] = {  // Windows-1251, 0x80..0xbf
        0x402, 0x403, 0x201a, 0x453, 0x201e, 0x2026, 0x2020, 0x2021, 0x20ac, 0x2030, 0x409,
        0x2039, 0x40a, 0x40c, 0x40b, 0x40f, 0x452, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
        0x2013, 0x2014, 0x98, 0x2122, 0x459, 0x203a, 0x45a, 0x45c, 0x45b, 0x45f, 0xa0, 0x40e,
        0x45e, 0x408, 0xa4, 0x490, 0xa6, 0xa7, 0x401, 0xa9, 0x404, 0xab, 0xac, 0xad, 0xae,
        0x407, 0xb0, 0xb1, 0x406, 0x456, 0x491, 0xb5, 0xb6, 0xb7, 0x451, 0x2116, 0x454, 0xbb,
        0x458, 0x405, 0x455, 0x457};
    size_t high = 0, paired = 0, latin = 0;
    for (size_t i = 0; i < s.size(); i++) {
        uint8_t c = uint8_t(s[i]);
        if (c >= 0xc0) {
            high++;
            if (i && uint8_t(s[i - 1]) >= 0xc0) paired++;
        } else if ((c | 32) >= 'a' && (c | 32) <= 'z') {
            latin++;
        }
    }
    bool russian = high >= 2 && paired * 2 >= high && high * 2 > latin;
    std::string out;
    for (char ch : s) {
        uint8_t c = uint8_t(ch);
        uint32_t u = c;
        if (russian && c >= 0x80) u = c >= 0xc0 ? 0x410u + c - 0xc0u : cyrillic[c - 0x80];
        else if (c >= 0x80 && c < 0xa0) u = c1[c - 0x80];
        appendUtf8(&out, u);
    }
    return out;
}

void addPicture(int type, std::string_view mime, std::string_view data, Tags* t)
{
    if (data.size() < 16 || data.size() > kMaxCover) return;
    if (!t->cover.empty() && type != 3) return;         // 3 = front cover
    t->cover = std::string(data);
    // By content: the declared type is often wrong ("image/jpg", "JPG").
    if (!memcmp(data.data(), "\x89PNG", 4)) t->coverType = "image/png";
    else if (!memcmp(data.data(), "\xff\xd8\xff", 3)) t->coverType = "image/jpeg";
    else if (!memcmp(data.data(), "GIF8", 4)) t->coverType = "image/gif";
    else if (!memcmp(data.data(), "RIFF", 4)) t->coverType = "image/webp";
    else if (!memcmp(data.data(), "BM", 2)) t->coverType = "image/bmp";
    else t->coverType = clean(legacyText(mime.substr(0, 64)));
}

uint64_t readId3v2(Source& in, uint64_t at, Tags* t)
{
    uint8_t h[10];
    if (!in.readAt(at, h, 10) || memcmp(h, "ID3", 3) || h[3] == 0xff || h[4] == 0xff ||
        ((h[6] | h[7] | h[8] | h[9]) & 0x80))
        return 0;
    int version = h[3];
    uint64_t size = syncsafe(h + 6), total = size + 10 + (version == 4 && (h[5] & 16) ? 10 : 0);
    if (version < 2 || version > 4) return total;
    size = std::min<uint64_t>(size, in.size() - in.tell());
    if (size > 2 * kMaxCover) return total;
    std::string body(size_t(size), 0);
    body.resize(in.read(body.data(), body.size()));
    if ((h[5] & 0x80) && version < 4) body = removeUnsync(body);
    auto bytes = [&](size_t i) { return reinterpret_cast<const uint8_t*>(body.data() + i); };
    size_t p = 0;
    if ((h[5] & 0x40) && version > 2 && body.size() >= 4)       // extended header
        p = version == 4 ? syncsafe(bytes(0)) : size_t(be32(bytes(0))) + 4;
    size_t head = version == 2 ? 6 : 10;
    while (p <= body.size() && body.size() - p > head) {
        char id[5] = {0};
        memcpy(id, bytes(p), version == 2 ? 3 : 4);
        if (!id[0]) break;                                      // padding
        const uint8_t* f = bytes(p);
        size_t n = version == 2 ? size_t(f[3] << 16 | f[4] << 8 | f[5])
                 : version == 3 ? be32(f + 4) : syncsafe(f + 4);
        // iTunes wrote plain sizes into version 2.4 tags.
        if (version == 4 && (be32(f + 4) & 0x80808080u)) n = be32(f + 4);
        int flags = version == 2 ? 0 : f[9];
        p += head;
        if (n > body.size() - p) break;
        if (!n) continue;
        std::string_view data(body.data() + p, n);
        p += n;
        std::string plain;
        if (version == 4) {
            if (flags & 0x0c) continue;                         // compressed, encrypted
            if (flags & 0x40) data = data.substr(1);            // group
            if (flags & 0x01) data = data.substr(std::min<size_t>(4, data.size()));
            if (flags & 0x02) data = plain = removeUnsync(data);
        } else if (version == 3) {
            if (flags & 0xc0) continue;
            if (flags & 0x20) data = data.substr(1);
        }
        id3Frame(id, data, t, version == 2);
    }
    return total;
}

void readId3v1(Source& in, Tags* t)
{
    char b[128];
    if (in.size() < 128 || !in.readAt(in.size() - 128, b, 128) || memcmp(b, "TAG", 3)) return;
    auto field = [&](int at, size_t n) {
        return clean(legacyText(std::string_view(b + at, strnlen(b + at, n))));
    };
    setOnce(&t->title, field(3, 30));
    setOnce(&t->artist, field(33, 30));
    setOnce(&t->album, field(63, 30));
    setOnce(&t->date, field(93, 4));
    setOnce(&t->comment, field(97, 30));
    if (!t->track && !b[125]) t->track = uint8_t(b[126]);
    if (t->genre.empty() && uint8_t(b[127]) < sizeof(kGenres) / sizeof(*kGenres))
        t->genre = kGenres[uint8_t(b[127])];
}

void addFlacPicture(std::string_view s, Tags* t)
{
    auto number = [&](size_t at) {
        return at + 4 <= s.size() ? be32(reinterpret_cast<const uint8_t*>(s.data() + at)) : 0;
    };
    size_t n = number(4);
    if (s.size() < 32 || n > s.size() - 32) return;
    std::string_view mime = s.substr(8, n);
    size_t at = 8 + n, about = number(at);
    if (about > s.size() - at - 24) return;
    at += 4 + about + 16;               // description, size, depth, colours
    size_t size = number(at);
    at += 4;
    if (at > s.size() || size > s.size() - at) return;
    addPicture(int(number(0)), mime, s.substr(at, size), t);
}

static std::string base64(std::string_view s)
{
    std::string out;
    uint32_t bits = 0;
    int count = 0;
    out.reserve(s.size() / 4 * 3);
    for (char c : s) {
        int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26
              : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) {
            if (c == '=') break;
            continue;
        }
        bits = bits << 6 | uint32_t(v);
        if (++count == 4) {
            out += char(bits >> 16), out += char(bits >> 8), out += char(bits);
            bits = 0, count = 0;
        }
    }
    if (count == 3) out += char(bits >> 10), out += char(bits >> 2);
    if (count == 2) out += char(bits >> 4);
    return out;
}

void addVorbisComment(std::string_view s, Tags* t)
{
    size_t eq = s.find('=');
    if (eq == std::string_view::npos || eq > 40) return;
    std::string key(s.substr(0, eq));
    for (char& c : key)
        if (c >= 'a' && c <= 'z') c = char(c - 32);
    std::string_view value = s.substr(eq + 1);
    if (key == "METADATA_BLOCK_PICTURE") {
        if (value.size() <= kMaxCover / 3 * 4) addFlacPicture(base64(value), t);
        return;
    }
    if (key == "COVERART") {            // an older habit: the bare picture
        if (value.size() <= kMaxCover / 3 * 4) addPicture(0, "", base64(value), t);
        return;
    }
    std::string text = clean(legacyText(value.substr(0, kMaxText)));
    if (key == "TITLE") setOnce(&t->title, text);
    else if (key == "ALBUM") setOnce(&t->album, text);
    else if (key == "ALBUMARTIST") setOnce(&t->albumArtist, text);
    else if (key == "DATE" || key == "YEAR") setOnce(&t->date, text);
    else if (key == "GENRE") setOnce(&t->genre, text);
    else if (key == "COMMENT" || key == "DESCRIPTION") setOnce(&t->comment, text);
    else if (key == "TRACKNUMBER" && !t->track) t->track = atoi(text.c_str());
    else if (key == "ARTIST" && !text.empty())      // may be repeated
        t->artist = t->artist.empty() ? text : t->artist + ", " + text;
}

}  // namespace audio
