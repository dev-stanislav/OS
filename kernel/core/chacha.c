/* The ChaCha20 block function (RFC 8439), the core of the random generator. */
#include "chacha.h"

static u32 rotl(u32 v, unsigned n) { return (v << n) | (v >> (32 - n)); }

#define QUARTER(a, b, c, d)                                                    \
    do {                                                                       \
        a += b, d = rotl(d ^ a, 16);                                           \
        c += d, b = rotl(b ^ c, 12);                                           \
        a += b, d = rotl(d ^ a, 8);                                            \
        c += d, b = rotl(b ^ c, 7);                                            \
    } while (0)

void chacha20_block(const u32 key[8], u32 counter, const u32 nonce[3], u8 out[64])
{
    u32 state[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
                     key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7],
                     counter, nonce[0], nonce[1], nonce[2]};
    u32 x[16];
    for (unsigned i = 0; i < 16; i++) x[i] = state[i];
    for (unsigned round = 0; round < 10; round++) {
        QUARTER(x[0], x[4], x[8], x[12]);
        QUARTER(x[1], x[5], x[9], x[13]);
        QUARTER(x[2], x[6], x[10], x[14]);
        QUARTER(x[3], x[7], x[11], x[15]);
        QUARTER(x[0], x[5], x[10], x[15]);
        QUARTER(x[1], x[6], x[11], x[12]);
        QUARTER(x[2], x[7], x[8], x[13]);
        QUARTER(x[3], x[4], x[9], x[14]);
    }
    for (unsigned i = 0; i < 16; i++) {
        u32 v = x[i] + state[i];
        out[i * 4] = (u8)v;
        out[i * 4 + 1] = (u8)(v >> 8);
        out[i * 4 + 2] = (u8)(v >> 16);
        out[i * 4 + 3] = (u8)(v >> 24);
    }
}
