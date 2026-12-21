/* Name and time conversions; tests/host/fat exercises the whole driver. */
#include "fat.h"

#include <kernel/ktest.h>
#include <kernel/string.h>
#include <kernel/time.h>

static bool basis_is(const char *name, const char *expected, u32 number)
{
    u8 out[11];
    fat_short_basis(name, strlen(name), out);
    if (number) fat_number_name(out, number);
    return !memcmp(out, expected, 11);
}
KTEST(fat_short_names)
{
    u8 out[11];
    KEXPECT(fat_plain_short("KERNEL.BIN", 10, out) && !memcmp(out, "KERNEL  BIN", 11));
    KEXPECT(fat_plain_short("A", 1, out) && !memcmp(out, "A          ", 11));
    KEXPECT(!fat_plain_short("kernel", 6, out));
    KEXPECT(!fat_plain_short("TOOLONGNAME", 11, out));
    KEXPECT(!fat_plain_short("A.B.C", 5, out));
    KEXPECT(!fat_plain_short(".PROFILE", 8, out));
    KEXPECT(!fat_plain_short("A.LONG", 6, out));
    KEXPECT(basis_is("Long file name.text", "LONGFI~1TEX", 1));
    KEXPECT(basis_is("a.tar.gz", "ATAR~12 GZ ", 12));
    KEXPECT(basis_is(".profile", "PROFIL     ", 0));
    KEXPECT(basis_is("+", "_~1        ", 1));
    KEXPECT(basis_is("LONGFILE.TXT", "LON~1234TXT", 1234));
}

KTEST(fat_unicode)
{
    static const char name[] = "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd1\x96\xd1\x82 \xf0\x9f\x98\x80";
    static const char lower[] = "\xd0\xbf\xd0\xa0\xd0\xb8\xd0\x92\xd1\x96\xd1\x82 \xf0\x9f\x98\x80";
    u16 units[FAT_NAME_MAX + 1];
    char back[40];
    int n = fat_utf8_to_utf16(name, sizeof(name) - 1, units);
    KEXPECT_EQ(n, 9);
    KEXPECT(units[0] == 0x41f && units[7] == 0xd83d && units[8] == 0xde00);
    KEXPECT_EQ(fat_utf16_to_utf8(units, (u32)n, back, sizeof(back)), sizeof(name) - 1);
    KEXPECT(!memcmp(name, back, sizeof(name)));
    KEXPECT(fat_same_name(name, sizeof(name) - 1, lower, sizeof(lower) - 1));
    KEXPECT(!fat_same_name(name, sizeof(name) - 1, lower, sizeof(lower) - 2));
    KEXPECT_EQ(fat_utf8_to_utf16("\xc0\x80", 2, units), -EINVAL);           /* overlong */
    KEXPECT_EQ(fat_utf8_to_utf16("\xed\xa0\x80", 3, units), -EINVAL);       /* a surrogate */
    KEXPECT_EQ(fat_utf8_to_utf16("\xe2\x82", 2, units), -EINVAL);           /* cut off */
    units[0] = 0xd800;
    KEXPECT_EQ(fat_utf16_to_utf8(units, 1, back, sizeof(back)), 0);
    units[0] = '/';
    KEXPECT_EQ(fat_utf16_to_utf8(units, 1, back, sizeof(back)), 0);
    units[0] = units[1] = '.';
    KEXPECT_EQ(fat_utf16_to_utf8(units, 2, back, sizeof(back)), 0);
}

KTEST(fat_times)
{
    u16 date, time;
    u8 cs;
    s64 ns = 1709209815ll * (s64)NSEC_PER_SEC + 250 * (s64)NSEC_PER_MSEC;   /* 2024-02-29 12:30:15 */
    fat_from_unix(ns, &date, &time, &cs);
    KEXPECT(date == (44 << 9 | 2 << 5 | 29) && time == (12 << 11 | 30 << 5 | 7) && cs == 125);
    KEXPECT_EQ(fat_to_unix(date, time, cs), ns);
    fat_from_unix(0, &date, &time, NULL);
    KEXPECT(date == (1 << 5 | 1) && time == 0);
    KEXPECT_EQ(fat_to_unix(0, 0, 0), 0);
    KEXPECT_EQ(fat_to_unix(0xffff, 0xffff, 0xff), 0);
}
