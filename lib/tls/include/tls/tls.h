/* TLS 1.2 client on top of BearSSL, with certificate and host name
 * verification against the system trust store.  There is no way to turn the
 * verification off. */
#ifndef TLS_TLS_H
#define TLS_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TLS_TRUST_STORE "/System/Library/Certificates/ca.pem"

typedef struct tls tls;
/* Performs the handshake on a connected TCP socket (which it then owns).
 * NULL on failure; the reason is copied to error. */
tls *tls_connect(int fd, const char *host, int timeout_ms, char *error, size_t error_size);
/* The same with a callback that is asked about five times per second while
 * waiting for the network; when it returns false the operation fails with
 * ECANCELED.  timeout_ms limits the whole handshake and later every wait
 * without progress (0 or less = 30 seconds).
 * errno after a failure: EACCES = the certificate was not accepted, ETIMEDOUT,
 * ECANCELED, ECONNRESET = connection lost, ENOENT = no usable trust store,
 * EPROTO = everything else. */
struct tls_options {
    int timeout_ms;
    bool (*keep_waiting)(void *context);
    void *context;
};
tls *tls_connect_with(int fd, const char *host, const struct tls_options *options,
                      char *error, size_t error_size);
/* Replaces timeout and callback, for a connection that is used again. */
void tls_set_options(tls *t, const struct tls_options *options);
/* Ready for another request: still open and nothing left to read. */
bool tls_idle(tls *t);
/* 0 = the peer closed the stream properly.  A connection that just breaks off
 * gives -1 with ECONNRESET, because the data may have been cut by an attacker. */
ssize_t tls_read(tls *t, void *buf, size_t n);
ssize_t tls_write(tls *t, const void *buf, size_t n);   /* writes and flushes all */
void tls_close(tls *t);
/* Negotiated parameters, for the browser's page information. */
const char *tls_cipher(const tls *t);                   /* "TLS 1.2, ECDHE-RSA-…" */
const char *tls_subject(const tls *t);                  /* server certificate, "CN=…, O=…" */
const char *tls_issuer(const tls *t);

/* Hashes and signatures for packages and updates. */
void tls_sha256(const void *data, size_t size, uint8_t out[32]);
bool tls_sha256_file(const char *path, uint8_t out[32]);
/* ECDSA P-256 over SHA-256; public key 65 bytes (uncompressed point),
 * signature in raw r||s form (64 bytes). */
bool tls_verify_p256(const uint8_t public_key[65], const uint8_t hash[32], const uint8_t signature[64]);
/* PBKDF2-HMAC-SHA256. */
void tls_pbkdf2(const char *password, size_t length, const uint8_t *salt, size_t salt_size,
                uint32_t rounds, uint8_t *out, size_t out_size);

#ifdef __cplusplus
}
#endif
#endif
