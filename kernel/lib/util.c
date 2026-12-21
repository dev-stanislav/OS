/* Checksums, number parsing and helpers shared with the host tests. */
#include <kernel/string.h>

int scnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    if (!size) return 0;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n < (int)size ? n : (int)size - 1;
}

static u32 crc_table[2][256];

static u32 crc_update(int which, u32 polynomial, u32 crc, const u8 *p, size_t n)
{
    u32 *table = crc_table[which];
    if (!table[1]) {
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int bit = 0; bit < 8; bit++) c = c & 1 ? (c >> 1) ^ polynomial : c >> 1;
            table[i] = c;
        }
    }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
    return ~crc;
}
u32 crc32(u32 seed, const void *data, size_t n)
{
    return crc_update(0, 0xedb88320u, seed, data, n);
}
u32 crc32c(u32 seed, const void *data, size_t n)
{
    return crc_update(1, 0x82f63b78u, seed, data, n);
}

int kstrtou64(const char *s, unsigned base, u64 *out)
{
    u64 value = 0;
    if (base == 0) {
        base = 10;
        if (s[0] == '0' && (s[1] | 32) == 'x') base = 16, s += 2;
        else if (s[0] == '0' && s[1]) base = 8, s++;
    } else if (base == 16 && s[0] == '0' && (s[1] | 32) == 'x') {
        s += 2;
    }
    if (!*s) return -EINVAL;
    for (; *s; s++) {
        unsigned digit;
        if (*s >= '0' && *s <= '9') digit = (unsigned)(*s - '0');
        else if ((*s | 32) >= 'a' && (*s | 32) <= 'z') digit = (unsigned)((*s | 32) - 'a' + 10);
        else return -EINVAL;
        if (digit >= base) return -EINVAL;
        if (__builtin_mul_overflow(value, (u64)base, &value) ||
            __builtin_add_overflow(value, (u64)digit, &value))
            return -ERANGE;
    }
    *out = value;
    return 0;
}

int kstrtou32(const char *s, unsigned base, u32 *out)
{
    u64 value;
    int error = kstrtou64(s, base, &value);
    if (error) return error;
    if (value > UINT32_MAX) return -ERANGE;
    *out = (u32)value;
    return 0;
}
