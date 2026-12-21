/* Shared by the files of lib/tls. */
#ifndef TLS_INTERNAL_H
#define TLS_INTERNAL_H

#include <bearssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- trust.c: the certificate authorities ------------------------------------ */
struct trust_root {
    br_x509_trust_anchor anchor;
    int64_t distrust_after;             /* 0 = trusted without condition */
};
struct trust_store {
    struct trust_root *roots;
    size_t count;
};
/* The system trust store, parsed on first use and kept for the life of the
 * process.  NULL and a readable reason when it can not be used. */
const struct trust_store *trust_system(char *error, size_t error_size);
/* Adds every certificate of a PEM text; false = out of memory or nothing usable. */
bool trust_parse(struct trust_store *store, const char *pem, size_t size);
void trust_free(struct trust_store *store);

/* --- cert.c: what BearSSL does not tell about the server certificate -------- */
struct cert_info {
    char subject[256], issuer[256];
    int64_t not_before, not_after;      /* seconds since 1970 */
    bool self_issued;                   /* subject and issuer are equal */
    bool server_auth;                   /* may be used by TLS servers */
    bool ip_match;                      /* names the requested IP address */
};
bool cert_parse(const uint8_t *der, size_t size, const uint8_t ip[4], struct cert_info *info);
/* "YYYYMMDDHHMMSSZ" (or a two digit year) to seconds since 1970, -1 = invalid. */
int64_t cert_time(const char *text, size_t length);

/* memset that the compiler can not remove. */
void tls_wipe(void *data, size_t size);

#endif
