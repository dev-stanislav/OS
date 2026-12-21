/* MD5 (RFC 1321), SHA-256 (FIPS 180-4), PBKDF2 (RFC 8018), and md5sum. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
static uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }

static void md5_block(uint32_t h[4], const uint8_t *p)
{
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
    };
    static const uint8_t shift[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++)
        w[i] = p[i * 4] | p[i * 4 + 1] << 8 | p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) f = (b & c) | (~b & d), g = i;
        else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) & 15;
        else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) & 15;
        else f = c ^ (b | ~d), g = (7 * i) & 15;
        f += a + k[i] + w[g];
        a = d;
        d = c;
        c = b;
        b += rol(f, shift[i / 16][i % 4]);
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d;
}

static void sha256_block(uint32_t h[8], const uint8_t *p)
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + w[i - 7] + (ror(a, 7) ^ ror(a, 18) ^ a >> 3) + (ror(b, 17) ^ ror(b, 19) ^ b >> 10);
    }
    memcpy(v, h, sizeof(v));
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) +
                      ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) +
                      ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof(*v));
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

/* Both hashes consume 64-byte blocks and differ only in the block function. */
static void absorb(uint32_t *h, uint64_t *length, uint8_t *block, const uint8_t *p, size_t n,
                   void (*compress)(uint32_t *, const uint8_t *))
{
    size_t used = *length & 63;
    *length += n;
    if (used) {
        size_t part = 64 - used < n ? 64 - used : n;
        memcpy(block + used, p, part);
        if (used + part < 64) return;
        compress(h, block);
        p += part;
        n -= part;
    }
    for (; n >= 64; p += 64, n -= 64) compress(h, p);
    if (n) memcpy(block, p, n);
}

void cmd_md5_init(struct cmd_md5 *c)
{
    *c = (struct cmd_md5){.h = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}};
}

void cmd_md5_update(struct cmd_md5 *c, const void *data, size_t n)
{
    absorb(c->h, &c->length, c->block, data, n, md5_block);
}

void cmd_md5_final(struct cmd_md5 *c, uint8_t out[16])
{
    static const uint8_t pad[64] = {0x80};
    uint64_t bits = c->length * 8;
    uint8_t tail[8];
    for (int i = 0; i < 8; i++) tail[i] = (uint8_t)(bits >> (i * 8));
    cmd_md5_update(c, pad, 1 + ((119 - (c->length & 63)) & 63));
    cmd_md5_update(c, tail, 8);
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)(c->h[i / 4] >> (i % 4 * 8));
}

void cmd_sha256_init(struct cmd_sha256 *c)
{
    *c = (struct cmd_sha256){.h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}};
}

void cmd_sha256_update(struct cmd_sha256 *c, const void *data, size_t n)
{
    absorb(c->h, &c->length, c->block, data, n, sha256_block);
}

void cmd_sha256_final(struct cmd_sha256 *c, uint8_t out[32])
{
    static const uint8_t pad[64] = {0x80};
    uint64_t bits = c->length * 8;
    uint8_t tail[8];
    for (int i = 0; i < 8; i++) tail[i] = (uint8_t)(bits >> (56 - i * 8));
    cmd_sha256_update(c, pad, 1 + ((119 - (c->length & 63)) & 63));
    cmd_sha256_update(c, tail, 8);
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(c->h[i / 4] >> (24 - i % 4 * 8));
}

void cmd_pbkdf2_sha256(const void *password, size_t password_len, const void *salt,
                       size_t salt_len, unsigned rounds, uint8_t *out, size_t out_len)
{
    uint8_t key[64] = {0}, pad[64];
    struct cmd_sha256 inner, outer, c;
    if (password_len > 64) {
        cmd_sha256_init(&c);
        cmd_sha256_update(&c, password, password_len);
        cmd_sha256_final(&c, key);
    } else {
        memcpy(key, password, password_len);
    }
    /* The padded keys are hashed once; every round starts from these states. */
    for (int i = 0; i < 64; i++) pad[i] = key[i] ^ 0x36;
    cmd_sha256_init(&inner);
    cmd_sha256_update(&inner, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = key[i] ^ 0x5c;
    cmd_sha256_init(&outer);
    cmd_sha256_update(&outer, pad, 64);
    for (uint32_t block = 1; out_len; block++) {
        uint8_t u[32], sum[32] = {0};
        uint8_t index[4] = {block >> 24, block >> 16, block >> 8, block};
        for (unsigned r = 0; r < rounds; r++) {
            c = inner;
            if (r == 0) {
                cmd_sha256_update(&c, salt, salt_len);
                cmd_sha256_update(&c, index, 4);
            } else {
                cmd_sha256_update(&c, u, 32);
            }
            cmd_sha256_final(&c, u);
            c = outer;
            cmd_sha256_update(&c, u, 32);
            cmd_sha256_final(&c, u);
            for (int i = 0; i < 32; i++) sum[i] ^= u[i];
        }
        size_t n = out_len < 32 ? out_len : 32;
        memcpy(out, sum, n);
        out += n;
        out_len -= n;
    }
}

/* --- md5sum, sha256sum --------------------------------------------------------- */
static bool sum_file(const char *path, bool sha, char *hex)
{
    FILE *f = cmd_open(path);
    if (!f) return false;
    struct cmd_md5 m;
    struct cmd_sha256 s;
    static uint8_t buf[32768];
    uint8_t digest[32];
    size_t n;
    cmd_md5_init(&m);
    cmd_sha256_init(&s);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (sha) cmd_sha256_update(&s, buf, n);
        else cmd_md5_update(&m, buf, n);
    }
    bool ok = !ferror(f);
    cmd_close(f, path);
    if (sha) cmd_sha256_final(&s, digest);
    else cmd_md5_final(&m, digest);
    for (int i = 0; i < (sha ? 32 : 16); i++) sprintf(hex + i * 2, "%02x", digest[i]);
    return ok;
}

static bool check_file(const char *list, bool sha)
{
    FILE *f = cmd_open(list);
    if (!f) return false;
    struct cbuf line = {0};
    size_t digits = sha ? 64 : 32, bad = 0, total = 0;
    char hex[65];
    while (cmd_getline(f, &line, NULL)) {
        size_t n = strspn(line.s, "0123456789abcdefABCDEF");
        if (n != digits || line.s[n] != ' ' || !line.s[n + 1] || !line.s[n + 2]) continue;
        total++;
        line.s[n] = 0;
        for (char *p = line.s; *p; p++) *p = (char)tolower((unsigned char)*p);
        const char *name = line.s + n + 2;
        bool read_ok = sum_file(name, sha, hex);
        bool same = read_ok && !strcmp(hex, line.s);
        printf("%s: %s\n", name, same ? "OK" : read_ok ? "FAILED" : "FAILED open or read");
        bad += !same;
    }
    cbuf_free(&line);
    cmd_close(f, list);
    if (!total) cmd_errx("%s: no checksum lines found", list);
    if (bad) cmd_errx("WARNING: %zu of %zu checksums did NOT match", bad, total);
    return total && !bad;
}

int cmd_sum_main(int argc, char **argv, bool sha256, const char *help)
{
    bool check = false;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "cbt", "check:c binary:b text:t")) != -1)
        if (c == 'c') check = true;
    static char *stdin_only[] = {"-", NULL};
    char **files = cmd_optind < argc ? argv + cmd_optind : stdin_only;
    for (; *files; files++) {
        char hex[65];
        if (check) check_file(*files, sha256);
        else if (sum_file(*files, sha256, hex)) printf("%s  %s\n", hex, *files);
        else cmd_status = 1;
    }
    return cmd_finish();
}
