/* Password hashes: PBKDF2-HMAC-SHA256 in the notation of passlib (the default)
 * and SHA-512-crypt after U. Drepper's public domain specification. */
#include "libc.h"
#include <crypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#define DEFAULT_ROUNDS 60000            /* PBKDF2; about 0.1 s on the oldest supported machines */
#define MAX_ROUNDS 10000000             /* a hostile hash must not stop the login for hours */
#define MAX_KEY 4096

static const char b64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
static const char ab64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789./";

/* Decimal number without leading zeros; NULL if malformed or > max. */
static const char *parse_rounds(const char *s, unsigned long max, unsigned long *out)
{
    unsigned long v = 0;
    if (*s < '1' || *s > '9') return NULL;
    for (; *s >= '0' && *s <= '9'; s++)
        if ((v = v * 10 + (unsigned long)(*s - '0')) > max) return NULL;
    *out = v;
    return s;
}

/* --- $pbkdf2-sha256$rounds$salt$hash ------------------------------------- */
/* Base64 without padding, with '.' instead of '+'. */
static char *encode(char *s, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? p[i + 1] : 0) << 8 | (i + 2 < n ? p[i + 2] : 0);
        size_t chars = n - i > 2 ? 4 : n - i + 1;
        for (size_t k = 0; k < chars; k++) *s++ = ab64[v >> (18 - 6 * k) & 63];
    }
    *s = 0;
    return s;
}
static int decode(const char *s, size_t len, uint8_t *out, size_t max)
{
    uint32_t v = 0;
    size_t n = 0;
    if (len % 4 == 1) return -1;
    for (size_t i = 0; i < len; i++) {
        const char *p = s[i] == '+' ? ab64 + 62 : memchr(ab64, s[i], 64);
        if (!p) return -1;
        v = v << 6 | (uint32_t)(p - ab64);
        if (i % 4) {
            if (n == max) return -1;
            out[n++] = (uint8_t)(v >> (6 - 2 * (i % 4)));
        }
    }
    return (int)n;
}
static char *crypt_pbkdf2(const char *key, size_t keylen, const char *setting, char *out)
{
    unsigned long rounds;
    uint8_t salt[64], hash[32];
    const char *s = parse_rounds(setting + 15, MAX_ROUNDS, &rounds);
    if (!s || *s++ != '$') return NULL;
    size_t len = strcspn(s, "$");
    int n = decode(s, len, salt, sizeof(salt));
    if (n < 0) return NULL;
    pbkdf2_hmac_sha256(key, keylen, salt, (size_t)n, (uint32_t)rounds, hash, 32);
    char *p = out + sprintf(out, "$pbkdf2-sha256$%lu$", rounds);
    p = encode(p, salt, (size_t)n);
    *p++ = '$';
    encode(p, hash, 32);
    explicit_bzero(hash, sizeof(hash));
    return out;
}

/* --- $6$[rounds=N$]salt$hash --------------------------------------------- */
static void repeat(struct sha512 *s, const uint8_t digest[64], size_t len)
{
    for (; len > 64; len -= 64) sha512_update(s, digest, 64);
    sha512_update(s, digest, len);
}
static char *crypt_sha512(const char *key, size_t keylen, const char *setting, char *out)
{
    static const char prefix[] = "rounds=";
    unsigned long rounds = 5000;
    const char *salt = setting + 3;
    int custom = !strncmp(salt, prefix, sizeof(prefix) - 1);
    if (custom) {
        const char *s = parse_rounds(salt + sizeof(prefix) - 1, MAX_ROUNDS, &rounds);
        if (!s || *s != '$') return NULL;
        salt = s + 1;
        if (rounds < 1000) rounds = 1000;
    }
    size_t saltlen = strcspn(salt, "$");
    if (saltlen > 16) saltlen = 16;
    for (size_t i = 0; i < saltlen; i++)
        if (salt[i] == ':' || salt[i] == '\n') return NULL;

    struct sha512 a, b;
    uint8_t digest[64], tmp[64], p[64], s[64];
    sha512_init(&b);
    sha512_update(&b, key, keylen);
    sha512_update(&b, salt, saltlen);
    sha512_update(&b, key, keylen);
    sha512_final(&b, tmp);

    sha512_init(&a);
    sha512_update(&a, key, keylen);
    sha512_update(&a, salt, saltlen);
    repeat(&a, tmp, keylen);
    for (size_t i = keylen; i; i >>= 1) i & 1 ? sha512_update(&a, tmp, 64) : sha512_update(&a, key, keylen);
    sha512_final(&a, digest);

    sha512_init(&b);                    /* DP and DS: replace the key and the salt below */
    for (size_t i = 0; i < keylen; i++) sha512_update(&b, key, keylen);
    sha512_final(&b, p);
    sha512_init(&b);
    for (int i = 0; i < 16 + digest[0]; i++) sha512_update(&b, salt, saltlen);
    sha512_final(&b, s);

    for (unsigned long i = 0; i < rounds; i++) {
        sha512_init(&a);
        i & 1 ? repeat(&a, p, keylen) : sha512_update(&a, digest, 64);
        if (i % 3) sha512_update(&a, s, saltlen);
        if (i % 7) repeat(&a, p, keylen);
        i & 1 ? sha512_update(&a, digest, 64) : repeat(&a, p, keylen);
        sha512_final(&a, digest);
    }

    char *w = out + sprintf(out, custom ? "$6$rounds=%lu$" : "$6$", rounds);
    memcpy(w, salt, saltlen);
    w += saltlen;
    *w++ = '$';
    for (int i = 0; i < 21; i++) {      /* the bytes in the order of the specification */
        int x = (i * 22) % 63;
        uint32_t v = (uint32_t)digest[x] << 16 | digest[(x + 21) % 63] << 8 | digest[(x + 42) % 63];
        for (int k = 0; k < 4; k++, v >>= 6) *w++ = b64[v & 63];
    }
    *w++ = b64[digest[63] & 63];
    *w++ = b64[digest[63] >> 6];
    *w = 0;
    explicit_bzero(digest, sizeof(digest));
    explicit_bzero(tmp, sizeof(tmp));
    explicit_bzero(p, sizeof(p));
    explicit_bzero(s, sizeof(s));
    return out;
}

/* --- Interface ----------------------------------------------------------- */
char *crypt_r(const char *key, const char *setting, char out[CRYPT_OUTPUT_SIZE])
{
    size_t n = strnlen(key, MAX_KEY + 1);
    char *r = NULL;
    if (n <= MAX_KEY) {                 /* SHA-512-crypt is quadratic in the length */
        if (!strncmp(setting, "$pbkdf2-sha256$", 15)) r = crypt_pbkdf2(key, n, setting, out);
        else if (!strncmp(setting, "$6$", 3) && n <= 512) r = crypt_sha512(key, n, setting, out);
    }
    if (!r) errno = EINVAL;
    return r;
}
char *crypt(const char *key, const char *setting)
{
    static char out[CRYPT_OUTPUT_SIZE];
    return crypt_r(key, setting, out);
}
char *crypt_gensalt(const char *prefix, unsigned long count, char out[CRYPT_OUTPUT_SIZE])
{
    uint8_t salt[16];
    if (getrandom(salt, sizeof(salt), 0) != sizeof(salt)) return NULL;
    if (count > MAX_ROUNDS) count = MAX_ROUNDS;
    if (!prefix || !strncmp(prefix, "$pbkdf2-sha256$", 15)) {
        encode(out + sprintf(out, "$pbkdf2-sha256$%lu$", count ? count : DEFAULT_ROUNDS), salt, 16);
    } else if (!strncmp(prefix, "$6$", 3)) {
        char *s = out + (count ? sprintf(out, "$6$rounds=%lu$", count < 1000 ? 1000 : count)
                               : sprintf(out, "$6$"));
        for (int i = 0; i < 16; i++) *s++ = b64[salt[i] & 63];
        *s = 0;
    } else {
        errno = EINVAL;
        return NULL;
    }
    return out;
}
int crypt_verify(const char *key, const char *hash)
{
    char out[CRYPT_OUTPUT_SIZE];
    if (!*hash) return !*key;
    size_t n = strlen(hash);
    if (!crypt_r(key, hash, out)) return 0;
    int ok = strlen(out) == n && !timingsafe_bcmp(out, hash, n);
    explicit_bzero(out, sizeof(out));
    return ok;
}
