/* Hashes, signatures and key derivation for the rest of the system. */
#include "internal.h"

#include <tls/tls.h>

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void tls_wipe(void *data, size_t size)
{
    memset(data, 0, size);
    __asm__ volatile("" : : "r"(data) : "memory");
}

void tls_sha256(const void *data, size_t size, uint8_t out[32])
{
    br_sha256_context hash;
    br_sha256_init(&hash);
    br_sha256_update(&hash, data, size);
    br_sha256_out(&hash, out);
}

bool tls_sha256_file(const char *path, uint8_t out[32])
{
    enum { CHUNK = 65536 };
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    uint8_t *buf = fd >= 0 ? malloc(CHUNK) : NULL;
    ssize_t n = -1;
    if (buf) {
        br_sha256_context hash;
        br_sha256_init(&hash);
        do {
            n = read(fd, buf, CHUNK);
            if (n > 0) br_sha256_update(&hash, buf, (size_t)n);
        } while (n > 0 || (n < 0 && errno == EINTR));
        if (n == 0) br_sha256_out(&hash, out);
    }
    int error = errno;
    free(buf);
    if (fd >= 0) close(fd);
    errno = error;
    return n == 0;
}

bool tls_verify_p256(const uint8_t public_key[65], const uint8_t hash[32], const uint8_t signature[64])
{
    uint8_t q[65];
    if (public_key[0] != 4) return false;       /* only uncompressed points */
    memcpy(q, public_key, sizeof(q));
    br_ec_public_key key = {.curve = BR_EC_secp256r1, .q = q, .qlen = sizeof(q)};
    return br_ecdsa_vrfy_raw_get_default()(br_ec_get_default(), hash, 32, &key, signature, 64) == 1;
}

void tls_pbkdf2(const char *password, size_t length, const uint8_t *salt, size_t salt_size,
                uint32_t rounds, uint8_t *out, size_t out_size)
{
    br_hmac_key_context key;
    br_hmac_context mac;
    uint8_t u[32], sum[32];
    br_hmac_key_init(&key, &br_sha256_vtable, password, length);
    for (uint32_t block = 1; out_size; block++) {
        uint8_t index[4];
        for (int i = 0; i < 4; i++) index[i] = (uint8_t)(block >> (24 - 8 * i));
        br_hmac_init(&mac, &key, 0);
        br_hmac_update(&mac, salt, salt_size);
        br_hmac_update(&mac, index, sizeof(index));
        br_hmac_out(&mac, u);
        memcpy(sum, u, sizeof(sum));
        for (uint32_t i = 1; i < rounds; i++) {
            br_hmac_init(&mac, &key, 0);
            br_hmac_update(&mac, u, sizeof(u));
            br_hmac_out(&mac, u);
            for (int k = 0; k < 32; k++) sum[k] ^= u[k];
        }
        size_t n = out_size < sizeof(sum) ? out_size : sizeof(sum);
        memcpy(out, sum, n);
        out += n;
        out_size -= n;
    }
    tls_wipe(&key, sizeof(key));
    tls_wipe(&mac, sizeof(mac));
    tls_wipe(u, sizeof(u));
    tls_wipe(sum, sizeof(sum));
}
