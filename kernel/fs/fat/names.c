/* Names and times in directory entries. */
#include "fat.h"

#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/time.h>

/* --- Unicode ---------------------------------------------------------------------- */
/* One code point; returns its length or 0 for malformed input. */
static u32 utf8_decode(const char *s, size_t len, u32 *cp)
{
    const u8 *p = (const u8 *)s;
    if (!len) return 0;
    if (p[0] < 0x80) return *cp = p[0], 1;
    u32 n = p[0] >= 0xf0 ? 4 : p[0] >= 0xe0 ? 3 : 2;
    if (p[0] < 0xc2 || p[0] > 0xf4 || n > len) return 0;
    u32 c = p[0] & (0x7f >> n);
    for (u32 i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80) return 0;
        c = c << 6 | (p[i] & 0x3f);
    }
    if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10ffff)) ||
        (c >= 0xd800 && c < 0xe000)) return 0;
    *cp = c;
    return n;
}
static u32 utf8_encode(u32 c, char *out)
{
    if (c < 0x80) return out[0] = (char)c, 1;
    u32 n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (u32 i = n - 1; i; i--, c >>= 6) out[i] = (char)(0x80 | (c & 0x3f));
    out[0] = (char)((0xf00 >> n) | c);
    return n;
}

u32 fat_utf16_to_utf8(const u16 *in, u32 units, char *out, u32 size)
{
    u32 n = 0;
    for (u32 i = 0; i < units; i++) {
        u32 c = in[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < units && in[i + 1] >= 0xdc00 &&
            in[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (in[++i] - 0xdc00u);
        else if (c >= 0xd800 && c < 0xe000) return 0;
        if (c < 0x20 || c == '/' || c == 0x7f || n + 5 > size) return 0;
        n += utf8_encode(c, out + n);
    }
    out[n] = 0;
    if ((n == 1 && out[0] == '.') || (n == 2 && out[0] == '.' && out[1] == '.')) return 0;
    return n;
}
int fat_utf8_to_utf16(const char *in, size_t len, u16 *out)
{
    int units = 0;
    for (size_t i = 0; i < len;) {
        u32 c, n = utf8_decode(in + i, len - i, &c);
        if (!n) return -EINVAL;
        i += n;
        if (units + 2 > FAT_NAME_MAX + 1) return -ENAMETOOLONG;
        if (c >= 0x10000) {
            out[units++] = (u16)(0xd7c0 + (c >> 10));
            c = 0xdc00 | (c & 0x3ff);
        }
        out[units++] = (u16)c;
    }
    return units > FAT_NAME_MAX ? -ENAMETOOLONG : units;
}

/* Capital to small letters for the alphabets that Windows treats alike. */
static u32 fold(u32 c)
{
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if ((c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3a9) ||
        (c >= 0x410 && c <= 0x42f))
        return c + 32;
    if (c >= 0x400 && c <= 0x40f) return c + 80;
    if ((c >= 0x100 && c <= 0x137 && c != 0x130 && c != 0x131) || (c >= 0x14a && c <= 0x177) ||
        (c >= 0x460 && c <= 0x481) || (c >= 0x48a && c <= 0x4bf) || (c >= 0x4d0 && c <= 0x52f) ||
        (c >= 0x1e00 && c <= 0x1e95) || (c >= 0x1ea0 && c <= 0x1eff))
        return c | 1;                   /* capitals are even */
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e) || (c >= 0x4c1 && c <= 0x4ce))
        return c + (c & 1);             /* capitals are odd */
    if (c >= 0x531 && c <= 0x556) return c + 48;
    return c;
}
bool fat_same_name(const char *a, size_t alen, const char *b, size_t blen)
{
    size_t i = 0, k = 0;
    while (i < alen && k < blen) {
        u32 x, y, n = utf8_decode(a + i, alen - i, &x), m = utf8_decode(b + k, blen - k, &y);
        if (!n || !m || fold(x) != fold(y)) return false;
        i += n;
        k += m;
    }
    return i == alen && k == blen;
}

/* --- 8.3 names -------------------------------------------------------------------------- */
/* Code page 437: what DOS stored for characters above 127. */
static const u16 cp437[128] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7,
    0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9,
    0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba,
    0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
    0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f,
    0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b,
    0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
    0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
    0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248,
    0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0,
};
static u32 short_part(const u8 *in, u32 max, bool lower, char *out)
{
    u32 len = max, n = 0;
    while (len && in[len - 1] == ' ') len--;
    for (u32 i = 0; i < len; i++) {
        u32 c = in[i];
        if (c >= 0x80) c = cp437[c - 0x80];
        else if (c < 0x20 || c == '/' || c == 0x7f) c = '_';    /* damaged, but reachable */
        else if (lower && c >= 'A' && c <= 'Z') c += 32;
        n += utf8_encode(c, out + n);
    }
    return n;
}
u32 fat_short_to_utf8(const struct fat_dirent *de, char *out, u32 size)
{
    u8 name[11];
    ASSERT(size >= 3 * 11 + 2);
    memcpy(name, de->name, 11);
    if (name[0] == 0x05) name[0] = 0xe5;
    u32 n = short_part(name, 8, de->lcase & 8, out);
    if (!n) out[n++] = '_';
    char ext[10];
    u32 m = short_part(name + 8, 3, de->lcase & 16, ext);
    if (m) {
        out[n++] = '.';
        memcpy(out + n, ext, m);
        n += m;
    }
    out[n] = 0;
    return n;
}
void fat_label_to_utf8(const u8 *raw, char *out)
{
    out[short_part(raw, 11, false, out)] = 0;
}
u8 fat_checksum(const u8 *name)
{
    u8 sum = 0;
    for (u32 i = 0; i < 11; i++) sum = (u8)((sum >> 1 | sum << 7) + name[i]);
    return sum;
}

bool fat_name_allowed(const char *name, size_t len)
{
    if (!len || name[len - 1] == '.' || name[len - 1] == ' ') return false;
    for (size_t i = 0; i < len; i++)
        if ((u8)name[i] < 0x20 || name[i] == 0x7f || strchr("\"*/:<>?\\|", name[i])) return false;
    return true;
}
static bool short_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           (c && strchr("!#$%&'()-@^_`{}~", c));
}
bool fat_plain_short(const char *name, size_t len, u8 *out)
{
    size_t dot = len;
    for (size_t i = 0; i < len; i++)
        if (name[i] == '.') {
            dot = i;
            break;
        }
    size_t ext = dot < len ? len - dot - 1 : 0;
    if (!dot || dot > 8 || ext > 3 || (dot < len && !ext)) return false;
    memset(out, ' ', 11);
    for (size_t i = 0; i < len; i++) {
        if (i == dot) continue;
        if (!short_char(name[i])) return false;
        out[i < dot ? i : 8 + i - dot - 1] = (u8)name[i];
    }
    return true;
}
void fat_short_basis(const char *name, size_t len, u8 *out)
{
    size_t dot = len;
    for (size_t i = len; i-- > 1;)
        if (name[i] == '.') {
            dot = i;
            break;
        }
    memset(out, ' ', 11);
    u32 n = 0;
    for (size_t i = 0; i < len; i++) {
        if (i == dot) {
            n = 8;
            continue;
        }
        if (n >= (i < dot ? 6u : 11u)) continue;
        char c = name[i];
        if ((c & 0xc0) == (char)0x80 || c == ' ' || c == '.') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[n++] = short_char(c) ? (u8)c : '_';
    }
    if (out[0] == ' ') out[0] = '_';
}
void fat_number_name(u8 *name, u32 number)
{
    char tail[12];
    u32 n = (u32)scnprintf(tail, sizeof(tail), "~%u", number), at = 8 - n;
    while (at && name[at - 1] == ' ') at--;
    memcpy(name + at, tail, n);
}

/* --- Times ----------------------------------------------------------------------------------- */
/* FAT stores local time without saying where; UTC is used throughout. */
s64 fat_to_unix(u16 date, u16 time, u8 cs)
{
    struct ktm tm = {.year = 1980 + (date >> 9), .month = date >> 5 & 15, .day = date & 31,
                     .hour = time >> 11, .minute = time >> 5 & 63, .second = (time & 31) * 2};
    if (tm.month < 1 || tm.month > 12 || tm.day < 1 || tm.hour > 23 || tm.minute > 59 ||
        tm.second > 59)
        return 0;
    s64 ns = ktm_to_unix(&tm) * (s64)NSEC_PER_SEC;
    return cs < 200 ? ns + cs * (s64)(10 * NSEC_PER_MSEC) : ns;
}
void fat_from_unix(s64 ns, u16 *date, u16 *time, u8 *cs)
{
    struct ktm tm;
    s64 seconds = ns >= 0 ? ns / (s64)NSEC_PER_SEC : 0;
    unix_to_ktm(seconds, &tm);
    if (tm.year < 1980) tm = (struct ktm){.year = 1980, .month = 1, .day = 1};
    if (tm.year > 2107) tm = (struct ktm){.year = 2107, .month = 12, .day = 31};
    *date = (u16)((tm.year - 1980) << 9 | tm.month << 5 | tm.day);
    *time = (u16)(tm.hour << 11 | tm.minute << 5 | tm.second / 2);
    if (cs) *cs = (u8)((tm.second & 1) * 100 +
                       (ns >= 0 ? ns % (s64)NSEC_PER_SEC / (s64)(10 * NSEC_PER_MSEC) : 0));
}
