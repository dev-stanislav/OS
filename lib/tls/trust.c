/* The certificate authorities: PEM text to BearSSL trust anchors. */
#include "internal.h"

#include <tls/tls.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STORE_MAX (4u << 20)            /* bytes of PEM */
#define CERTIFICATE_MAX 16384           /* bytes of DER */

struct growing {
    uint8_t *data;
    size_t size;
    bool failed;
};
static void append_name(void *context, const void *data, size_t size)
{
    struct growing *g = context;
    uint8_t *more = g->failed ? NULL : realloc(g->data, g->size + size + 1);
    if (!more) {
        g->failed = true;
        return;
    }
    memcpy(more + g->size, data, size);
    g->data = more;
    g->size += size;
}
static uint8_t *copy(const uint8_t *data, size_t size, bool *failed)
{
    uint8_t *p = malloc(size ? size : 1);
    if (p) memcpy(p, data, size);
    else *failed = true;
    return p;
}

static void free_anchor(br_x509_trust_anchor *a)
{
    free(a->dn.data);
    if (a->pkey.key_type == BR_KEYTYPE_RSA) {
        free(a->pkey.key.rsa.n);
        free(a->pkey.key.rsa.e);
    } else if (a->pkey.key_type == BR_KEYTYPE_EC) {
        free(a->pkey.key.ec.q);
    }
}

/* Certificates that can not be used (not an authority, unknown key type) are
 * skipped; false only when out of memory. */
static bool add_certificate(struct trust_store *store, const uint8_t *der, size_t size,
                            int64_t distrust_after)
{
    struct growing name = {0};
    br_x509_decoder_context decoder;
    br_x509_decoder_init(&decoder, append_name, &name);
    br_x509_decoder_push(&decoder, der, size);
    const br_x509_pkey *key = br_x509_decoder_get_pkey(&decoder);
    if (name.failed || !key || !br_x509_decoder_isCA(&decoder)) {
        free(name.data);
        return !name.failed;
    }
    struct trust_root root = {.distrust_after = distrust_after};
    bool failed = false;
    root.anchor.dn.data = name.data;
    root.anchor.dn.len = name.size;
    root.anchor.flags = BR_X509_TA_CA;
    root.anchor.pkey.key_type = key->key_type;
    if (key->key_type == BR_KEYTYPE_RSA) {
        root.anchor.pkey.key.rsa.n = copy(key->key.rsa.n, key->key.rsa.nlen, &failed);
        root.anchor.pkey.key.rsa.nlen = key->key.rsa.nlen;
        root.anchor.pkey.key.rsa.e = copy(key->key.rsa.e, key->key.rsa.elen, &failed);
        root.anchor.pkey.key.rsa.elen = key->key.rsa.elen;
    } else {
        root.anchor.pkey.key.ec.curve = key->key.ec.curve;
        root.anchor.pkey.key.ec.q = copy(key->key.ec.q, key->key.ec.qlen, &failed);
        root.anchor.pkey.key.ec.qlen = key->key.ec.qlen;
    }
    if (!failed && store->count % 32 == 0) {
        void *more = realloc(store->roots, (store->count + 32) * sizeof(root));
        if (more) store->roots = more;
        else failed = true;
    }
    if (failed) {
        free_anchor(&root.anchor);
        return false;
    }
    store->roots[store->count++] = root;
    return true;
}

static int base64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

bool trust_parse(struct trust_store *store, const char *pem, size_t size)
{
    static const char begin[] = "-----BEGIN CERTIFICATE-----", end[] = "-----END CERTIFICATE-----";
    static const char distrust[] = "# Distrust-After: ";
    uint8_t *der = malloc(CERTIFICATE_MAX);
    size_t used = 0, before = store->count;
    uint32_t bits = 0;
    int nbits = 0;
    int64_t distrust_after = 0;
    bool inside = false, good = false, memory = der != NULL;
    for (const char *p = pem, *limit = pem + size; memory && p < limit;) {
        const char *eol = memchr(p, '\n', (size_t)(limit - p));
        size_t n = (size_t)((eol ? eol : limit) - p);
        const char *line = p;
        p += n + (eol != NULL);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
        if (n == sizeof(begin) - 1 && !memcmp(line, begin, n)) {
            inside = good = true;
            used = 0, bits = 0, nbits = 0;
        } else if (n == sizeof(end) - 1 && !memcmp(line, end, n)) {
            if (inside && good) memory = add_certificate(store, der, used, distrust_after);
            inside = false;
            distrust_after = 0;
        } else if (inside) {
            for (size_t i = 0; i < n && line[i] != '='; i++) {
                int value = base64_value(line[i]);
                if (value < 0 || used == CERTIFICATE_MAX) {
                    good = false;
                    break;
                }
                bits = bits << 6 | (uint32_t)value;
                nbits += 6;
                if (nbits >= 8) der[used++] = (uint8_t)(bits >> (nbits -= 8));
            }
        } else if (n > sizeof(distrust) - 1 && !memcmp(line, distrust, sizeof(distrust) - 1)) {
            distrust_after = cert_time(line + sizeof(distrust) - 1, n - (sizeof(distrust) - 1));
            /* An unreadable condition must not turn into unconditional trust. */
            if (distrust_after <= 0) distrust_after = 1;
        }
    }
    free(der);
    return memory && store->count > before;
}

void trust_free(struct trust_store *store)
{
    for (size_t i = 0; i < store->count; i++) free_anchor(&store->roots[i].anchor);
    free(store->roots);
    memset(store, 0, sizeof(*store));
}

static char *read_store(const char *path, size_t *size, char *error, size_t error_size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    char *text = NULL;
    size_t used = 0;
    if (fd < 0 || fstat(fd, &st) < 0) {
        snprintf(error, error_size, "The certificate store %s can not be opened: %s", path,
                 strerror(errno));
    } else if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (off_t)STORE_MAX) {
        snprintf(error, error_size, "The certificate store %s is damaged", path);
    } else if (!(text = malloc((size_t)st.st_size))) {
        snprintf(error, error_size, "Out of memory");
    } else {
        while (used < (size_t)st.st_size) {
            ssize_t n = read(fd, text + used, (size_t)st.st_size - used);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            used += (size_t)n;
        }
    }
    if (fd >= 0) close(fd);
    *size = used;
    return text;
}

const struct trust_store *trust_system(char *error, size_t error_size)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static struct trust_store store;
    const struct trust_store *result = NULL;
    char path[1024] = TLS_TRUST_STORE;
#ifndef __minios__
    const char *root = getenv("MINIOS_ROOT");       /* native tests, like base::rootPath() */
    if (root) snprintf(path, sizeof(path), "%s%s", root, TLS_TRUST_STORE);
#endif
    pthread_mutex_lock(&lock);
    if (store.count) {
        result = &store;
    } else {
        size_t size;
        char *text = read_store(path, &size, error, error_size);
        if (text && trust_parse(&store, text, size)) {
            result = &store;
        } else if (text) {
            snprintf(error, error_size, "The certificate store %s has no usable certificates", path);
            trust_free(&store);
        }
        free(text);
    }
    pthread_mutex_unlock(&lock);
    return result;
}
