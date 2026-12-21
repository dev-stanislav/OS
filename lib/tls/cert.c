/* A small, strict reader for the fields of the server certificate that
 * BearSSL's validator does not report: names for display, validity (to explain
 * a failure), extended key usage and IP addresses.  Whether the certificate is
 * genuine is decided by BearSSL alone. */
#include "internal.h"

#include <stdio.h>
#include <string.h>

struct der {
    const uint8_t *p, *end;
};
enum {
    DER_INTEGER = 0x02, DER_OID = 0x06, DER_UTF8 = 0x0c, DER_T61 = 0x14, DER_UTC_TIME = 0x17,
    DER_TIME = 0x18, DER_BMP = 0x1e, DER_SEQUENCE = 0x30, DER_SET = 0x31, DER_BOOL = 0x01,
    DER_OCTETS = 0x04,
};

/* Takes the next element from *in. */
static bool der_next(struct der *in, uint8_t *tag, struct der *content)
{
    size_t left = (size_t)(in->end - in->p);
    if (left < 2 || (in->p[0] & 0x1f) == 0x1f) return false;
    *tag = in->p[0];
    size_t length = in->p[1], header = 2;
    if (length & 0x80) {
        size_t bytes = length & 0x7f;
        if (bytes == 0 || bytes > 3 || left < 2 + bytes) return false;
        length = 0;
        for (size_t i = 0; i < bytes; i++) length = length << 8 | in->p[2 + i];
        header += bytes;
    }
    if (length > left - header) return false;
    content->p = in->p + header;
    content->end = content->p + length;
    in->p = content->end;
    return true;
}
static bool der_expect(struct der *in, uint8_t tag, struct der *content)
{
    uint8_t found;
    return der_next(in, &found, content) && found == tag;
}
static bool der_equal(const struct der *d, const void *bytes, size_t n)
{
    return (size_t)(d->end - d->p) == n && !memcmp(d->p, bytes, n);
}

/* --- names ----------------------------------------------------------------- */
struct text {
    char *buf;
    size_t size, used;
};
static void put_char(struct text *t, uint32_t c)
{
    char utf8[4];
    size_t n;
    if (c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x2028 || c == 0x2029 ||
        (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) ||
        (c >= 0xd800 && c < 0xe000) || c > 0x10ffff)
        c = '?';                        /* nothing that could disturb the display */
    if (c < 0x80) utf8[0] = (char)c, n = 1;
    else if (c < 0x800) utf8[0] = (char)(0xc0 | c >> 6), utf8[1] = (char)(0x80 | (c & 63)), n = 2;
    else if (c < 0x10000) {
        utf8[0] = (char)(0xe0 | c >> 12);
        utf8[1] = (char)(0x80 | (c >> 6 & 63));
        utf8[2] = (char)(0x80 | (c & 63));
        n = 3;
    } else {
        utf8[0] = (char)(0xf0 | c >> 18);
        utf8[1] = (char)(0x80 | (c >> 12 & 63));
        utf8[2] = (char)(0x80 | (c >> 6 & 63));
        utf8[3] = (char)(0x80 | (c & 63));
        n = 4;
    }
    if (t->used + n >= t->size) return;
    memcpy(t->buf + t->used, utf8, n);
    t->used += n;
    t->buf[t->used] = 0;
}
static void put_string(struct text *t, uint8_t tag, struct der value)
{
    const uint8_t *p = value.p, *end = value.end;
    if (tag == DER_BMP) {
        for (; end - p >= 2; p += 2) put_char(t, (uint32_t)p[0] << 8 | p[1]);
        return;
    }
    while (p < end) {
        uint32_t c = *p++;
        int more = tag == DER_T61 || c < 0xc2 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : c < 0xf5 ? 3 : 0;
        if (c >= 0x80 && tag != DER_T61 && !more) c = 0xfffd;
        if (more) {
            uint32_t code = c & (0x3fu >> more);
            int i = 0;
            for (; i < more && p < end && (*p & 0xc0) == 0x80; i++) code = code << 6 | (*p++ & 63);
            static const uint32_t least[] = {0, 0x80, 0x800, 0x10000};
            c = i == more && code >= least[more] ? code : 0xfffd;
        }
        put_char(t, c);
    }
}
/* "CN=…, O=…, C=…": the parts people can use, in this order. */
static void name_text(struct der name, char *buf, size_t size)
{
    static const struct {
        char label[4];
        uint8_t oid[3];
    } parts[] = {{"CN", {0x55, 4, 3}}, {"O", {0x55, 4, 10}}, {"OU", {0x55, 4, 11}}, {"C", {0x55, 4, 6}}};
    struct text out = {buf, size, 0};
    buf[0] = 0;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        struct der names = name, set, pair, oid, value;
        /* The unit is only interesting when there is no better name. */
        if (parts[i].oid[2] == 11 && out.used) continue;
        while (der_expect(&names, DER_SET, &set))
            while (der_expect(&set, DER_SEQUENCE, &pair)) {
                uint8_t tag;
                if (!der_expect(&pair, DER_OID, &oid) || !der_equal(&oid, parts[i].oid, 3) ||
                    !der_next(&pair, &tag, &value))
                    continue;
                for (const char *s = out.used ? ", " : ""; *s; s++) put_char(&out, (uint8_t)*s);
                for (const char *s = parts[i].label; *s; s++) put_char(&out, (uint8_t)*s);
                put_char(&out, '=');
                put_string(&out, tag, value);
                goto next_part;         /* only the first of its kind */
            }
    next_part:;
    }
}

/* --- time ------------------------------------------------------------------- */
int64_t cert_time(const char *text, size_t length)
{
    int digits[14];
    size_t year_digits = length == 13 ? 2 : 4, n = year_digits + 10;
    if (length != 13 && length != 15) return -1;
    if (text[length - 1] != 'Z') return -1;
    for (size_t i = 0; i < n; i++) {
        if (text[i] < '0' || text[i] > '9') return -1;
        digits[i] = text[i] - '0';
    }
    int64_t year = digits[0] * 10 + digits[1];
    const int *d = digits + year_digits;
    if (year_digits == 2) year += year < 50 ? 2000 : 1900;
    else year = year * 100 + digits[2] * 10 + digits[3];
    int month = d[0] * 10 + d[1], day = d[2] * 10 + d[3];
    int hour = d[4] * 10 + d[5], minute = d[6] * 10 + d[7], second = d[8] * 10 + d[9];
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60)
        return -1;
    /* Days since 1970-01-01 in the Gregorian calendar, years starting in March. */
    if (month <= 2) year--, month += 12;
    int64_t days = year * 365 + year / 4 - year / 100 + year / 400 + (153 * (month - 3) + 2) / 5 +
                   day - 1 - 719468;
    return days * 86400 + hour * 3600 + minute * 60 + second;
}
static int64_t time_value(struct der *in)
{
    struct der value;
    uint8_t tag;
    if (!der_next(in, &tag, &value) || (tag != DER_UTC_TIME && tag != DER_TIME)) return -1;
    size_t length = (size_t)(value.end - value.p);
    if (length != (tag == DER_UTC_TIME ? 13u : 15u)) return -1;
    return cert_time((const char *)value.p, length);
}

/* --- extensions ------------------------------------------------------------- */
static void read_extensions(struct der list, const uint8_t ip[4], struct cert_info *info)
{
    static const uint8_t alt_name[] = {0x55, 0x1d, 17}, key_usage[] = {0x55, 0x1d, 37};
    static const uint8_t server_auth[] = {0x2b, 6, 1, 5, 5, 7, 3, 1}, any_usage[] = {0x55, 0x1d, 37, 0};
    struct der extension, oid, value, items, item;
    while (der_expect(&list, DER_SEQUENCE, &extension)) {
        uint8_t tag;
        if (!der_expect(&extension, DER_OID, &oid) || !der_next(&extension, &tag, &value)) continue;
        if (tag == DER_BOOL && !der_next(&extension, &tag, &value)) continue;
        if (tag != DER_OCTETS || !der_expect(&value, DER_SEQUENCE, &items)) continue;
        if (der_equal(&oid, alt_name, sizeof(alt_name))) {
            while (der_next(&items, &tag, &item))
                if (tag == 0x87 && ip && der_equal(&item, ip, 4)) info->ip_match = true;
        } else if (der_equal(&oid, key_usage, sizeof(key_usage))) {
            info->server_auth = false;
            while (der_next(&items, &tag, &item))
                if (tag == DER_OID && (der_equal(&item, server_auth, sizeof(server_auth)) ||
                                       der_equal(&item, any_usage, sizeof(any_usage))))
                    info->server_auth = true;
        }
    }
}

bool cert_parse(const uint8_t *der, size_t size, const uint8_t ip[4], struct cert_info *info)
{
    struct der in = {der, der + size}, certificate, tbs, skip, issuer, subject, validity;
    uint8_t tag;
    memset(info, 0, sizeof(*info));
    info->server_auth = true;           /* unless an extension limits the use */
    if (!der_expect(&in, DER_SEQUENCE, &certificate) || !der_expect(&certificate, DER_SEQUENCE, &tbs) ||
        !der_next(&tbs, &tag, &skip))
        return false;
    if (tag == 0xa0 && !der_next(&tbs, &tag, &skip)) return false;          /* version */
    if (tag != DER_INTEGER || !der_expect(&tbs, DER_SEQUENCE, &skip) ||     /* serial, algorithm */
        !der_expect(&tbs, DER_SEQUENCE, &issuer) || !der_expect(&tbs, DER_SEQUENCE, &validity) ||
        !der_expect(&tbs, DER_SEQUENCE, &subject) || !der_expect(&tbs, DER_SEQUENCE, &skip))
        return false;
    info->not_before = time_value(&validity);
    info->not_after = time_value(&validity);
    if (info->not_before == -1 || info->not_after == -1) return false;
    info->self_issued = der_equal(&subject, issuer.p, (size_t)(issuer.end - issuer.p));
    name_text(subject, info->subject, sizeof(info->subject));
    name_text(issuer, info->issuer, sizeof(info->issuer));
    while (der_next(&tbs, &tag, &skip)) {
        struct der list;
        if (tag == 0xa3 && der_expect(&skip, DER_SEQUENCE, &list)) read_extensions(list, ip, info);
    }
    return true;
}
