/* SHA-256, SHA-512 (FIPS 180-4), HMAC and PBKDF2 (RFC 2104, RFC 8018). */
#include "libc.h"
#include <crypt.h>
#include <endian.h>
#include <string.h>

/* The round constants: fractions of the cube roots of the first primes.  Those
 * of SHA-256 are the upper halves of the first 64 of SHA-512. */
static const uint64_t K[80] = {
    0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc,
    0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118,
    0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
    0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694,
    0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
    0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
    0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4,
    0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70,
    0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
    0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
    0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30,
    0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
    0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8,
    0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3,
    0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
    0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b,
    0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178,
    0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
    0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c,
    0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817,
};

#define ROR(x, n) ((x) >> (n) | (x) << (8 * sizeof(x) - (n)))
#define CH(x, y, z) (((x) & ((y) ^ (z))) ^ (z))
#define MAJ(x, y, z) (((x) & (y)) | ((z) & ((x) | (y))))

/* Both functions differ only in word size, rounds and shifts. */
#define COMPRESS(name, word, rounds, load, k, S0a, S0b, S0c, S1a, S1b, S1c, s0a, s0b, s0c, s1a, s1b, s1c) \
static void name(word h[8], const uint8_t *p)                                  \
{                                                                              \
    word w[16], v[8];                                                          \
    for (int i = 0; i < 16; i++) {                                             \
        memcpy(&w[i], p + i * sizeof(word), sizeof(word));                     \
        w[i] = load(w[i]);                                                     \
    }                                                                          \
    memcpy(v, h, sizeof(v));                                                   \
    for (int i = 0; i < rounds; i++) {                                         \
        if (i >= 16) {                                                         \
            word a = w[(i + 1) & 15], b = w[(i + 14) & 15];                    \
            w[i & 15] += w[(i + 9) & 15] + (ROR(a, s0a) ^ ROR(a, s0b) ^ a >> s0c) \
                         + (ROR(b, s1a) ^ ROR(b, s1b) ^ b >> s1c);             \
        }                                                                      \
        word t1 = v[7] + (ROR(v[4], S1a) ^ ROR(v[4], S1b) ^ ROR(v[4], S1c))    \
                  + CH(v[4], v[5], v[6]) + (word)(k) + w[i & 15];              \
        word t2 = (ROR(v[0], S0a) ^ ROR(v[0], S0b) ^ ROR(v[0], S0c)) + MAJ(v[0], v[1], v[2]); \
        v[7] = v[6], v[6] = v[5], v[5] = v[4], v[4] = v[3] + t1;               \
        v[3] = v[2], v[2] = v[1], v[1] = v[0], v[0] = t1 + t2;                 \
    }                                                                          \
    for (int i = 0; i < 8; i++) h[i] += v[i];                                  \
}
COMPRESS(compress256, uint32_t, 64, be32toh, K[i] >> 32, 2, 13, 22, 6, 11, 25, 7, 18, 3, 17, 19, 10)
COMPRESS(compress512, uint64_t, 80, be64toh, K[i], 28, 34, 39, 14, 18, 41, 1, 8, 7, 19, 61, 6)

#define HASH(name, word, bytes, out, store)                                    \
void name##_update(struct name *s, const void *data, size_t len)               \
{                                                                              \
    const uint8_t *p = data;                                                   \
    size_t used = s->len % sizeof(s->buf);                                     \
    s->len += len;                                                             \
    if (used) {                                                                \
        size_t n = sizeof(s->buf) - used < len ? sizeof(s->buf) - used : len;  \
        memcpy(s->buf + used, p, n);                                           \
        if (used + n < sizeof(s->buf)) return;                                 \
        compress##bytes(s->h, s->buf);                                         \
        p += n, len -= n;                                                      \
    }                                                                          \
    for (; len >= sizeof(s->buf); p += sizeof(s->buf), len -= sizeof(s->buf))  \
        compress##bytes(s->h, p);                                              \
    if (len) memcpy(s->buf, p, len);                                           \
}                                                                              \
void name##_final(struct name *s, uint8_t digest[out])                         \
{                                                                              \
    size_t used = s->len % sizeof(s->buf);                                     \
    uint64_t bits = htobe64(s->len * 8), high = htobe64(s->len >> 61);         \
    s->buf[used++] = 0x80;                                                     \
    if (used > sizeof(s->buf) - 2 * sizeof(word)) {                            \
        memset(s->buf + used, 0, sizeof(s->buf) - used);                       \
        compress##bytes(s->h, s->buf);                                         \
        used = 0;                                                              \
    }                                                                          \
    memset(s->buf + used, 0, sizeof(s->buf) - used);                           \
    if (sizeof(word) == 8) memcpy(s->buf + sizeof(s->buf) - 16, &high, 8);     \
    memcpy(s->buf + sizeof(s->buf) - 8, &bits, 8);                             \
    compress##bytes(s->h, s->buf);                                             \
    for (int i = 0; i < 8; i++) {                                              \
        word v = store(s->h[i]);                                               \
        memcpy(digest + i * sizeof(v), &v, sizeof(v));                         \
    }                                                                          \
    explicit_bzero(s, sizeof(*s));                                             \
}
HASH(sha256, uint32_t, 256, 32, htobe32)
HASH(sha512, uint64_t, 512, 64, htobe64)

void sha256_init(struct sha256 *s)
{
    *s = (struct sha256){ .h = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f,
                                 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 } };
}
void sha512_init(struct sha512 *s)
{
    *s = (struct sha512){ .h = { 0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b,
                                 0xa54ff53a5f1d36f1, 0x510e527fade682d1, 0x9b05688c2b3e6c1f,
                                 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179 } };
}

/* The key as two prepared states, so PBKDF2 hashes two blocks per round. */
struct hmac { struct sha256 inner, outer; };
static void hmac_init(struct hmac *h, const void *key, size_t len)
{
    uint8_t pad[64] = { 0 };
    if (len > 64) {
        sha256_init(&h->inner);
        sha256_update(&h->inner, key, len);
        sha256_final(&h->inner, pad);
    } else if (len) {
        memcpy(pad, key, len);
    }
    for (int i = 0; i < 64; i++) pad[i] ^= 0x36;
    sha256_init(&h->inner);
    sha256_update(&h->inner, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] ^= 0x36 ^ 0x5c;
    sha256_init(&h->outer);
    sha256_update(&h->outer, pad, 64);
    explicit_bzero(pad, sizeof(pad));
}
static void hmac_final(struct sha256 *inner, const struct hmac *h, uint8_t out[32])
{
    struct sha256 outer = h->outer;
    sha256_final(inner, out);
    sha256_update(&outer, out, 32);
    sha256_final(&outer, out);
}
void hmac_sha256(const void *key, size_t keylen, const void *data, size_t len, uint8_t out[32])
{
    struct hmac h;
    hmac_init(&h, key, keylen);
    struct sha256 inner = h.inner;
    sha256_update(&inner, data, len);
    hmac_final(&inner, &h, out);
    explicit_bzero(&h, sizeof(h));
}
void pbkdf2_hmac_sha256(const void *pw, size_t pwlen, const void *salt, size_t saltlen, uint32_t rounds,
                        uint8_t *out, size_t outlen)
{
    struct hmac h;
    hmac_init(&h, pw, pwlen);
    for (uint32_t block = 1; outlen; block++) {
        uint8_t u[32], t[32];
        uint32_t number = htobe32(block);
        struct sha256 s = h.inner;
        sha256_update(&s, salt, saltlen);
        sha256_update(&s, &number, 4);
        hmac_final(&s, &h, u);
        memcpy(t, u, 32);
        for (uint32_t i = 1; i < rounds; i++) {
            s = h.inner;
            sha256_update(&s, u, 32);
            hmac_final(&s, &h, u);
            for (int k = 0; k < 32; k++) t[k] ^= u[k];
        }
        size_t n = outlen < 32 ? outlen : 32;
        memcpy(out, t, n);
        out += n, outlen -= n;
        explicit_bzero(u, sizeof(u));
        explicit_bzero(t, sizeof(t));
    }
    explicit_bzero(&h, sizeof(h));
}
