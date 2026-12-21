/* ChaCha20 against the test vector of RFC 8439, section 2.3.2. */
#include "chacha.h"
#include <kernel/ktest.h>
#include <kernel/string.h>

KTEST(chacha20_rfc8439_block)
{
    static const u8 expected[64] = {
        0x10, 0xf1, 0xe7, 0xe4, 0xd1, 0x3b, 0x59, 0x15, 0x50, 0x0f, 0xdd, 0x1f, 0xa3, 0x20,
        0x71, 0xc4, 0xc7, 0xd1, 0xf4, 0xc7, 0x33, 0xc0, 0x68, 0x03, 0x04, 0x22, 0xaa, 0x9a,
        0xc3, 0xd4, 0x6c, 0x4e, 0xd2, 0x82, 0x64, 0x46, 0x07, 0x9f, 0xaa, 0x09, 0x14, 0xc2,
        0xd7, 0x05, 0xd9, 0x8b, 0x02, 0xa2, 0xb5, 0x12, 0x9c, 0xd1, 0xde, 0x16, 0x4e, 0xb9,
        0xcb, 0xd0, 0x83, 0xe8, 0xa2, 0x50, 0x3c, 0x4e};
    u32 key[8];
    const u32 nonce[3] = {0x09000000, 0x4a000000, 0x00000000};
    u8 out[64], other[64];
    for (u32 i = 0; i < 8; i++)
        key[i] = (4 * i) | ((4 * i + 1) << 8) | ((4 * i + 2) << 16) | ((4 * i + 3) << 24);
    chacha20_block(key, 1, nonce, out);
    KEXPECT(!memcmp(out, expected, sizeof(out)));
    /* Counter and key both change the whole block. */
    chacha20_block(key, 2, nonce, other);
    KEXPECT(memcmp(out, other, sizeof(out)) != 0);
    unsigned same = 0;
    for (unsigned i = 0; i < 64; i++) same += out[i] == other[i];
    KEXPECT(same < 8);
    key[7] ^= 1;
    chacha20_block(key, 1, nonce, other);
    same = 0;
    for (unsigned i = 0; i < 64; i++) same += out[i] == other[i];
    KEXPECT(same < 8);
}
