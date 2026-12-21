/* Formatted output into a buffer. */
#include <kernel/string.h>

struct out {
    char *buf;
    size_t size, n;
};

static void put(struct out *o, char c)
{
    if (o->n + 1 < o->size) o->buf[o->n] = c;
    o->n++;
}

enum { LEFT = 1, ZERO = 2, PLUS = 4, SPACE = 8, ALT = 16, UPPER = 32, SIGNED = 64 };

static void pad(struct out *o, char c, int n)
{
    while (n-- > 0) put(o, c);
}

static void put_text(struct out *o, const char *s, int len, int width, unsigned flags)
{
    if (!(flags & LEFT)) pad(o, ' ', width - len);
    for (int i = 0; i < len; i++) put(o, s[i]);
    if (flags & LEFT) pad(o, ' ', width - len);
}

static void put_number(struct out *o, u64 value, unsigned base, int width,
                       int precision, unsigned flags)
{
    const char *digits = flags & UPPER ? "0123456789ABCDEF" : "0123456789abcdef";
    char text[24], prefix[3];
    int n = 0, np = 0;

    if (flags & SIGNED) {
        if ((s64)value < 0) prefix[np++] = '-', value = 0 - value;
        else if (flags & PLUS) prefix[np++] = '+';
        else if (flags & SPACE) prefix[np++] = ' ';
    } else if ((flags & ALT) && base == 16 && value) {
        prefix[np++] = '0';
        prefix[np++] = flags & UPPER ? 'X' : 'x';
    }
    /* 32-bit division is much cheaper than the 64-bit helper on i686. */
    while (value > 0xffffffffu) text[n++] = digits[value % base], value /= base;
    for (u32 v = (u32)value; v; v /= base) text[n++] = digits[v % base];
    if ((flags & ALT) && base == 8 && precision <= n) precision = n + 1;
    if (precision < 0) {
        precision = 1;
        if ((flags & ZERO) && !(flags & LEFT) && width - np > precision) precision = width - np;
    }
    int zeros = precision > n ? precision - n : 0;
    int total = np + zeros + n;
    if (!(flags & LEFT)) pad(o, ' ', width - total);
    for (int i = 0; i < np; i++) put(o, prefix[i]);
    pad(o, '0', zeros);
    while (n) put(o, text[--n]);
    if (flags & LEFT) pad(o, ' ', width - total);
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct out o = {buf, size, 0};
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        unsigned flags = 0;
        int width = 0, precision = -1, size_mod = 0;    /* -2 hh .. 2 ll */
        for (fmt++;; fmt++) {
            if (*fmt == '-') flags |= LEFT;
            else if (*fmt == '0') flags |= ZERO;
            else if (*fmt == '+') flags |= PLUS;
            else if (*fmt == ' ') flags |= SPACE;
            else if (*fmt == '#') flags |= ALT;
            else break;
        }
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) flags |= LEFT, width = -width;
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        }
        if (*fmt == '.') {
            precision = 0;
            if (*++fmt == '*') precision = va_arg(ap, int), fmt++;
            else while (*fmt >= '0' && *fmt <= '9') precision = precision * 10 + (*fmt++ - '0');
        }
        for (;; fmt++) {
            if (*fmt == 'l') size_mod++;
            else if (*fmt == 'h') size_mod--;
            else if (*fmt == 'z' || *fmt == 't') size_mod = 1;
            else if (*fmt == 'j') size_mod = 2;
            else break;
        }
        u64 value;
        switch (*fmt) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
            bool is_signed = *fmt == 'd' || *fmt == 'i';
            if (size_mod >= 2) value = va_arg(ap, u64);
            else if (size_mod == 1)
                value = is_signed ? (u64)(s64)va_arg(ap, long) : va_arg(ap, unsigned long);
            else {
                int v = va_arg(ap, int);
                if (size_mod == -1) v = is_signed ? (short)v : (u16)v;
                if (size_mod <= -2) v = is_signed ? (signed char)v : (u8)v;
                value = is_signed ? (u64)(s64)v : (unsigned)v;
            }
            if (is_signed) flags |= SIGNED;
            if (*fmt == 'X') flags |= UPPER;
            unsigned base = *fmt == 'x' || *fmt == 'X' ? 16 : *fmt == 'o' ? 8 : 10;
            put_number(&o, value, base, width, precision, flags);
            break;
        }
        case 'c': {
            char c = (char)va_arg(ap, int);
            put_text(&o, &c, 1, width, flags);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t len = strnlen(s, precision < 0 ? 0x7fffffff : (size_t)precision);
            put_text(&o, s, (int)len, width, flags);
            break;
        }
        case 'p': {
            const u8 *p = va_arg(ap, const u8 *);
            char text[24];
            if (fmt[1] == 'I' && fmt[2] == '4') {
                fmt += 2;
                int n = snprintf(text, sizeof(text), "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
                put_text(&o, text, n, width, flags);
            } else if (fmt[1] == 'M') {
                fmt++;
                int n = snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x",
                                 p[0], p[1], p[2], p[3], p[4], p[5]);
                put_text(&o, text, n, width, flags);
            } else {
                put_number(&o, (uintptr_t)p, 16, width, sizeof(void *) * 2, flags);
            }
            break;
        }
        case '%':
            put(&o, '%');
            break;
        default:                /* unknown conversion: show it verbatim */
            put(&o, '%');
            if (!*fmt) fmt--;
            else put(&o, *fmt);
        }
    }
    if (size) buf[o.n < size ? o.n : size - 1] = 0;
    return (int)o.n;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
