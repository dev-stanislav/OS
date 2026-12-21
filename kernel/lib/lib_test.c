/* Tests of the kernel library. */
#include <kernel/ktest.h>
#include <kernel/string.h>

KTEST(lib_printf)
{
    char b[96];
    KEXPECT_EQ(snprintf(b, sizeof(b), "%d|%5d|%-5d|%05d", -7, 42, 42, -42), 20);
    KEXPECT(!strcmp(b, "-7|   42|42   |-0042"));
    snprintf(b, sizeof(b), "%x %#X %08x %llu", 0xbeefu, 0xbeefu, 0x1234u, 18446744073709551615ull);
    KEXPECT(!strcmp(b, "beef 0XBEEF 00001234 18446744073709551615"));
    snprintf(b, sizeof(b), "[%.3s] [%6.2s] %c%% %lld", "abcdef", "xyz", 'q', -9223372036854775807ll - 1);
    KEXPECT(!strcmp(b, "[abc] [    xy] q% -9223372036854775808"));
    KEXPECT_EQ(snprintf(b, 5, "123456789"), 9);
    KEXPECT(!strcmp(b, "1234"));
    KEXPECT_EQ(scnprintf(b, 5, "123456789"), 4);
}
#ifdef __MINIOS_KERNEL__
KTEST(lib_printf_addresses)
{
    char b[64];
    const u8 mac[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};
    snprintf(b, sizeof(b), "%pI4 %pM", (const void *)mac, (const void *)mac);
    KEXPECT(!strcmp(b, "82.84.0.18 52:54:00:12:34:56"));
}
#endif
KTEST(lib_memory)
{
    u8 a[80], b[80];
    for (unsigned i = 0; i < sizeof(a); i++) a[i] = b[i] = (u8)i;
    memmove(a + 5, a + 1, 60);
    for (unsigned i = 0; i < 60; i++) KEXPECT_EQ(a[i + 5], i + 1);
    memcpy(a, b, sizeof(a));
    memmove(a + 1, a + 9, 60);
    for (unsigned i = 0; i < 60; i++) KEXPECT_EQ(a[i + 1], i + 9);
    for (unsigned offset = 0; offset < 5; offset++) {
        memset(a, 0x11, sizeof(a));
        memset(a + offset, 0xee, 33);
        KEXPECT(offset == 0 || a[offset - 1] == 0x11);
        KEXPECT(a[offset] == 0xee && a[offset + 32] == 0xee && a[offset + 33] == 0x11);
    }
    KEXPECT(memcmp("abc", "abd", 3) < 0 && memcmp("a\xff", "a\x01", 2) > 0);
}
KTEST(lib_checksums)
{
    KEXPECT_EQ(crc32(0, "123456789", 9), 0xcbf43926u);
    KEXPECT_EQ(crc32c(0, "123456789", 9), 0xe3069283u);
    KEXPECT_EQ(crc32c(crc32c(0, "1234", 4), "56789", 5), 0xe3069283u);
}
KTEST(lib_parse)
{
    u64 v;
    u32 w;
    KEXPECT_EQ(kstrtou64("0x1F", 0, &v), 0);
    KEXPECT_EQ(v, 31);
    KEXPECT_EQ(kstrtou64("18446744073709551616", 10, &v), -ERANGE);
    KEXPECT_EQ(kstrtou64("12a", 10, &v), -EINVAL);
    KEXPECT_EQ(kstrtou64("", 10, &v), -EINVAL);
    KEXPECT_EQ(kstrtou32("4294967296", 0, &w), -ERANGE);
}
KTEST(lib_strings)
{
    char b[8];
    KEXPECT_EQ(strlcpy(b, "123456789", sizeof(b)), 9);
    KEXPECT(!strcmp(b, "1234567"));
    b[3] = 0;
    KEXPECT_EQ(strlcat(b, "abcdef", sizeof(b)), 9);
    KEXPECT(!strcmp(b, "123abcd"));
    KEXPECT(strstr("hello world", "o w") && !strstr("hello", "world"));
    KEXPECT(!strcasecmp("MiniOS", "minios") && strcasecmp("a", "b") < 0);
}
