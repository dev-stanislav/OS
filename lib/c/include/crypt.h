#ifndef _CRYPT_H
#define _CRYPT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
/* Password hashes: "$pbkdf2-sha256$rounds$salt$hash" (the default) and
 * SHA-512-crypt "$6$[rounds=N$]salt$hash".  NULL with errno = EINVAL for any
 * other setting.  crypt() returns a static buffer. */
#define CRYPT_OUTPUT_SIZE 256
char *crypt(const char *key, const char *setting);
char *crypt_r(const char *key, const char *setting, char out[CRYPT_OUTPUT_SIZE]);
/* A fresh random setting; prefix NULL = the default method, count 0 = the
 * default cost.  Returns `out`. */
char *crypt_gensalt(const char *prefix, unsigned long count, char out[CRYPT_OUTPUT_SIZE]);
/* 1 if `key` matches the stored `hash`, in constant time; locked ("*", "!...")
 * and malformed hashes never match, an empty hash matches an empty key. */
int crypt_verify(const char *key, const char *hash);

/* The primitives, also useful for checksums of packages and files. */
struct sha256 {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
};
struct sha512 {
    uint64_t h[8];
    uint64_t len;
    uint8_t buf[128];
};
void sha256_init(struct sha256 *s);
void sha256_update(struct sha256 *s, const void *data, size_t len);
void sha256_final(struct sha256 *s, uint8_t out[32]);
void sha512_init(struct sha512 *s);
void sha512_update(struct sha512 *s, const void *data, size_t len);
void sha512_final(struct sha512 *s, uint8_t out[64]);
void hmac_sha256(const void *key, size_t keylen, const void *data, size_t len,
                 uint8_t out[32]);
void pbkdf2_hmac_sha256(const void *pw, size_t pwlen, const void *salt, size_t saltlen,
                        uint32_t rounds, uint8_t *out, size_t outlen);
__END_DECLS

#endif
