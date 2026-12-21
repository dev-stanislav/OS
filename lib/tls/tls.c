/* TLS 1.2 client connections: BearSSL's engine plus sockets, time limits,
 * certificate policy and messages people can understand. */
#include "internal.h"

#include <tls/tls.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_TIMEOUT_MS 30000
#define WAIT_SLICE_MS 200               /* how often keep_waiting() is asked */
#define LEAF_MAX 65536
#define DAYS_TO_1970 719528             /* BearSSL counts from year 0 */
/* No MiniOS with this library existed before; an earlier clock is not set. */
#define OLDEST_TIME 1767225600          /* 2026-01-01 */

/* Wraps BearSSL's validator.  The server's own certificate comes first in the
 * chain; it is held back until it is complete, because its date of issue
 * decides which authorities may vouch for it (struct trust_root). */
struct verifier {
    const br_x509_class *vtable;        /* must be first */
    br_x509_minimal_context minimal;
    const struct trust_store *store;
    br_x509_trust_anchor *anchors;
    const char *host;                   /* NULL: an IP address, checked here */
    uint8_t ip[4];
    uint8_t *leaf;
    uint32_t leaf_size, leaf_used;
    unsigned index;
    unsigned error;
    struct cert_info info;
};

struct tls {
    br_ssl_client_context client;
    struct verifier verifier;
    int fd;
    struct tls_options options;
    int64_t deadline;                   /* of the handshake, 0 = per wait */
    int error;                          /* errno value; the connection is unusable */
    char host[256];
    char cipher[64];
    uint8_t buffer[BR_SSL_BUFSIZE_BIDI];
};

/* --- certificate policy ------------------------------------------------------ */
static void verifier_start_chain(const br_x509_class **ctx, const char *server_name)
{
    struct verifier *v = (struct verifier *)(void *)ctx;
    (void)server_name;                  /* the engine has none for IP addresses */
    v->index = 0;
    v->error = 0;
    v->minimal.vtable->start_chain(&v->minimal.vtable, v->host);
}
static void verifier_start_cert(const br_x509_class **ctx, uint32_t length)
{
    struct verifier *v = (struct verifier *)(void *)ctx;
    if (v->index) {
        v->minimal.vtable->start_cert(&v->minimal.vtable, length);
        return;
    }
    free(v->leaf);
    v->leaf = length && length <= LEAF_MAX ? malloc(length) : NULL;
    v->leaf_size = v->leaf ? length : 0;
    v->leaf_used = 0;
    if (!v->leaf) v->error = BR_ERR_X509_LIMIT_EXCEEDED;
}
static void verifier_append(const br_x509_class **ctx, const unsigned char *data, size_t size)
{
    struct verifier *v = (struct verifier *)(void *)ctx;
    if (v->index) {
        v->minimal.vtable->append(&v->minimal.vtable, data, size);
    } else if (size <= v->leaf_size - v->leaf_used) {
        memcpy(v->leaf + v->leaf_used, data, size);
        v->leaf_used += (uint32_t)size;
    }
}
static void verifier_end_cert(const br_x509_class **ctx)
{
    struct verifier *v = (struct verifier *)(void *)ctx;
    if (v->index++ == 0) {
        if (!v->error && !cert_parse(v->leaf, v->leaf_used, v->host ? NULL : v->ip, &v->info))
            v->error = BR_ERR_X509_UNEXPECTED;
        if (v->error) return;
        size_t n = 0;
        for (size_t i = 0; i < v->store->count; i++) {
            const struct trust_root *root = &v->store->roots[i];
            if (!root->distrust_after || v->info.not_before <= root->distrust_after)
                v->anchors[n++] = root->anchor;
        }
        v->minimal.trust_anchors_num = n;
        v->minimal.vtable->start_cert(&v->minimal.vtable, v->leaf_used);
        v->minimal.vtable->append(&v->minimal.vtable, v->leaf, v->leaf_used);
    }
    v->minimal.vtable->end_cert(&v->minimal.vtable);
}
static unsigned verifier_end_chain(const br_x509_class **ctx)
{
    struct verifier *v = (struct verifier *)(void *)ctx;
    if (!v->error) v->error = v->minimal.vtable->end_chain(&v->minimal.vtable);
    if (!v->error && !v->index) v->error = BR_ERR_X509_EMPTY_CHAIN;
    if (!v->error && !v->info.server_auth) v->error = BR_ERR_X509_FORBIDDEN_KEY_USAGE;
    if (!v->error && !v->host && !v->info.ip_match) v->error = BR_ERR_X509_BAD_SERVER_NAME;
    return v->error;
}
static const br_x509_pkey *verifier_get_pkey(const br_x509_class *const *ctx, unsigned *usages)
{
    const struct verifier *v = (const struct verifier *)(const void *)ctx;
    return v->error ? NULL : v->minimal.vtable->get_pkey(&v->minimal.vtable, usages);
}
static const br_x509_class verifier_class = {
    sizeof(struct verifier), verifier_start_chain, verifier_start_cert, verifier_append,
    verifier_end_cert, verifier_end_chain, verifier_get_pkey,
};

/* --- algorithms --------------------------------------------------------------- */
static const struct {
    uint16_t id;
    const char *name;
} suites[] = {
    {BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, "ECDHE-ECDSA-CHACHA20-POLY1305"},
    {BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256, "ECDHE-RSA-CHACHA20-POLY1305"},
    {BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, "ECDHE-ECDSA-AES128-GCM-SHA256"},
    {BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256, "ECDHE-RSA-AES128-GCM-SHA256"},
    {BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, "ECDHE-ECDSA-AES256-GCM-SHA384"},
    {BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, "ECDHE-RSA-AES256-GCM-SHA384"},
};
enum { SUITES = sizeof(suites) / sizeof(suites[0]) };

static void configure(tls *t, const struct trust_store *store)
{
    br_ssl_client_context *cc = &t->client;
    br_ssl_engine_context *eng = &cc->eng;
    struct verifier *v = &t->verifier;
    uint16_t order[SUITES];
    /* AES first only where the processor has instructions for it: the
     * constant-time C version is much slower than ChaCha20. */
    int first = br_aes_x86ni_ctr_get_vtable() ? 2 : 0;
    for (int i = 0; i < SUITES; i++) order[i] = suites[(i + first) % SUITES].id;

    br_ssl_client_zero(cc);
    br_ssl_engine_set_versions(eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(eng, order, SUITES);
    br_ssl_engine_add_flags(eng, BR_OPT_NO_RENEGOTIATION);
    br_ssl_client_set_default_rsapub(cc);
    br_ssl_engine_set_default_rsavrfy(eng);
    br_ssl_engine_set_default_ecdsa(eng);
    br_ssl_engine_set_default_aes_gcm(eng);
    br_ssl_engine_set_default_chapol(eng);
    br_ssl_engine_set_prf_sha256(eng, &br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(eng, &br_tls12_sha384_prf);

    br_x509_minimal_init(&v->minimal, &br_sha256_vtable, v->anchors, 0);
    br_x509_minimal_set_rsa(&v->minimal, br_ssl_engine_get_rsavrfy(eng));
    br_x509_minimal_set_ecdsa(&v->minimal, br_ssl_engine_get_ec(eng), br_ssl_engine_get_ecdsa(eng));
    br_x509_minimal_set_minrsa(&v->minimal, 2048 / 8);
    /* No MD5 and SHA-1: signatures made with them are refused. */
    static const br_hash_class *const hashes[] = {&br_sha256_vtable, &br_sha384_vtable, &br_sha512_vtable};
    static const int ids[] = {br_sha256_ID, br_sha384_ID, br_sha512_ID};
    for (int i = 0; i < 3; i++) {
        br_ssl_engine_set_hash(eng, ids[i], hashes[i]);
        br_x509_minimal_set_hash(&v->minimal, ids[i], hashes[i]);
    }
    time_t now = time(NULL);
    if (now < 0) now = 0;
    br_x509_minimal_set_time(&v->minimal, (uint32_t)(now / 86400) + DAYS_TO_1970, (uint32_t)(now % 86400));
    v->vtable = &verifier_class;
    v->store = store;
    br_ssl_engine_set_x509(eng, &v->vtable);
    br_ssl_engine_set_buffer(eng, t->buffer, sizeof(t->buffer), 1);
}

/* --- transport ------------------------------------------------------------------ */
static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int fail(tls *t, int error)
{
    if (!t->error) t->error = error;
    errno = t->error;
    return -1;
}

static int wait_socket(tls *t, short events)
{
    int64_t end = t->deadline ? t->deadline : now_ms() + t->options.timeout_ms;
    for (;;) {
        struct pollfd p = {.fd = t->fd, .events = events};
        int64_t left = end - now_ms();
        if (left <= 0) return fail(t, ETIMEDOUT);
        if (t->options.keep_waiting && left > WAIT_SLICE_MS) left = WAIT_SLICE_MS;
        int n = poll(&p, 1, (int)left);
        if (n > 0) return 0;            /* errors show up in recv() and send() */
        if (n < 0 && errno != EINTR) return fail(t, errno);
        if (t->options.keep_waiting && !t->options.keep_waiting(t->options.context))
            return fail(t, ECANCELED);
    }
}

/* Moves records until the engine is in one of the `wanted` states (0 = until
 * everything is sent).  0 = reached, 1 = closed properly, -1 = failed. */
static int pump(tls *t, unsigned wanted)
{
    br_ssl_engine_context *eng = &t->client.eng;
    if (t->error) return fail(t, t->error);
    for (;;) {
        unsigned state = br_ssl_engine_current_state(eng);
        size_t size;
        if (state & BR_SSL_CLOSED) {
            int error = br_ssl_engine_last_error(eng);
            return error == BR_ERR_OK ? 1 : fail(t, EPROTO);
        }
        if (state & wanted) return 0;
        if (!wanted && !(state & BR_SSL_SENDREC)) return 0;
        short events = 0;
        if (state & BR_SSL_SENDREC) {
            unsigned char *buf = br_ssl_engine_sendrec_buf(eng, &size);
            ssize_t n = send(t->fd, buf, size, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n > 0) {
                br_ssl_engine_sendrec_ack(eng, (size_t)n);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            /* The peer may have sent an alert before it closed: read on. */
            if (n < 0 && errno != EAGAIN && !(state & BR_SSL_RECVREC)) return fail(t, errno);
            if (n == 0 || errno == EAGAIN) events |= POLLOUT;
        }
        if (state & BR_SSL_RECVREC) {
            unsigned char *buf = br_ssl_engine_recvrec_buf(eng, &size);
            ssize_t n = recv(t->fd, buf, size, MSG_DONTWAIT);
            if (n > 0) {
                br_ssl_engine_recvrec_ack(eng, (size_t)n);
                continue;
            }
            if (n == 0) return fail(t, ECONNRESET);     /* no close_notify: cut off */
            if (errno == EINTR) continue;
            if (errno != EAGAIN) return fail(t, errno);
            events |= POLLIN;
        }
        if (!events) return fail(t, EPROTO);
        if (wait_socket(t, events) < 0) return -1;
    }
}

/* --- messages ------------------------------------------------------------------- */
static void format_date(int64_t when, char out[32])
{
    time_t t = (time_t)when;
    struct tm tm;
    if (!gmtime_r(&t, &tm) || !strftime(out, 32, "%Y-%m-%d", &tm)) snprintf(out, 32, "?");
}

/* Explains why the handshake failed; returns the errno value for it. */
static int explain(const tls *t, char *out, size_t size)
{
    const struct cert_info *info = &t->verifier.info;
    int error = br_ssl_engine_last_error(&t->client.eng);
    time_t now = time(NULL);
    char today[32], date[32];
    format_date(now, today);
    if (t->error != EPROTO) {
        if (t->error == ETIMEDOUT)
            snprintf(out, size, "%s did not answer in time (TLS handshake)", t->host);
        else if (t->error == ECANCELED)
            snprintf(out, size, "Cancelled");
        else if (t->error == ECONNRESET || t->error == EPIPE)
            snprintf(out, size, "%s closed the connection during the TLS handshake", t->host);
        else
            snprintf(out, size, "Connection to %s failed: %s", t->host, strerror(t->error));
        return t->error == EPIPE ? ECONNRESET : t->error;
    }
    if (error >= BR_ERR_RECV_FATAL_ALERT && error < BR_ERR_RECV_FATAL_ALERT + 256) {
        int alert = error - BR_ERR_RECV_FATAL_ALERT;
        if (alert == 40 || alert == 70 || alert == 71)
            snprintf(out, size, "%s refuses TLS 1.2 with modern encryption (alert %d)", t->host, alert);
        else if (alert == 112)
            snprintf(out, size, "The server does not know the name %s", t->host);
        else
            snprintf(out, size, "%s aborted the TLS handshake (alert %d)", t->host, alert);
        return EPROTO;
    }
    if (error < BR_ERR_X509_OK || error > BR_ERR_X509_NOT_TRUSTED) {
        if (error == BR_ERR_BAD_VERSION || error == BR_ERR_UNSUPPORTED_VERSION)
            snprintf(out, size, "%s does not speak TLS or no acceptable version of it", t->host);
        else if (error == BR_ERR_BAD_CIPHER_SUITE)
            snprintf(out, size, "%s offers no acceptable encryption", t->host);
        else
            snprintf(out, size, "%s sent an invalid TLS message (error %d)", t->host, error);
        return EPROTO;
    }
    /* With an unset clock every certificate looks "not yet valid". */
    if (error == BR_ERR_X509_EXPIRED && now < OLDEST_TIME) {
        snprintf(out, size, "The date of this computer (%s) is wrong, so the certificate of %s "
                 "can not be checked. Set date and time and try again", today, t->host);
        return EACCES;
    }
    switch (error) {
    case BR_ERR_X509_EXPIRED:
        if (now < info->not_before) {
            format_date(info->not_before, date);
            snprintf(out, size, "The certificate of %s is not valid before %s; today is %s. "
                     "Check the date of this computer", t->host, date, today);
        } else if (now > info->not_after) {
            format_date(info->not_after, date);
            snprintf(out, size, "The certificate of %s expired on %s (today is %s)", t->host, date, today);
        } else {
            snprintf(out, size, "A certificate that vouches for %s has expired", t->host);
        }
        break;
    case BR_ERR_X509_BAD_SERVER_NAME:
        snprintf(out, size, "The certificate does not belong to %s but to: %s", t->host,
                 info->subject[0] ? info->subject : "(no name)");
        break;
    case BR_ERR_X509_NOT_TRUSTED:
        if (info->self_issued)
            snprintf(out, size, "The certificate of %s is self-signed, no known authority "
                     "vouches for it", t->host);
        else
            snprintf(out, size, "The certificate of %s was issued by an unknown authority: %s",
                     t->host, info->issuer[0] ? info->issuer : "(no name)");
        break;
    case BR_ERR_X509_BAD_SIGNATURE:
        snprintf(out, size, "The certificate of %s has a forged signature", t->host);
        break;
    case BR_ERR_X509_UNSUPPORTED:
    case BR_ERR_X509_WEAK_PUBLIC_KEY:
        snprintf(out, size, "The certificate of %s uses an outdated or unknown algorithm", t->host);
        break;
    case BR_ERR_X509_FORBIDDEN_KEY_USAGE:
        snprintf(out, size, "The certificate of %s is not meant for servers", t->host);
        break;
    case BR_ERR_X509_NOT_CA:
        snprintf(out, size, "The certificate of %s was issued by someone who is not an authority", t->host);
        break;
    default:
        snprintf(out, size, "The certificate of %s is invalid (error %d)", t->host, error);
    }
    return EACCES;
}

/* --- interface --------------------------------------------------------------------- */
void tls_set_options(tls *t, const struct tls_options *options)
{
    t->options = *options;
    if (t->options.timeout_ms <= 0) t->options.timeout_ms = DEFAULT_TIMEOUT_MS;
}

static bool get_entropy(void *buf, size_t size)
{
    uint8_t *p = buf;
    while (size) {
        ssize_t n = getrandom(p, size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

static void destroy(tls *t)
{
    close(t->fd);
    free(t->verifier.leaf);
    free(t->verifier.anchors);
    tls_wipe(t, sizeof(*t));
    free(t);
}

tls *tls_connect_with(int fd, const char *host, const struct tls_options *options,
                      char *error, size_t error_size)
{
    char scratch[8];
    uint8_t seed[48];
    int code = EPROTO;
    if (!error || !error_size) error = scratch, error_size = sizeof(scratch);
    error[0] = 0;
    size_t length = strlen(host);
    if (length && host[length - 1] == '.') length--;
    const struct trust_store *store = NULL;
    tls *t = NULL;
    if (length == 0 || length >= sizeof(t->host)) {
        snprintf(error, error_size, "Invalid host name");
        code = EINVAL;
    } else if (!(store = trust_system(error, error_size))) {
        code = ENOENT;
    } else if (!(t = calloc(1, sizeof(*t))) ||
               !(t->verifier.anchors = malloc(store->count * sizeof(*t->verifier.anchors)))) {
        snprintf(error, error_size, "Out of memory");
        code = ENOMEM;
    } else if (!get_entropy(seed, sizeof(seed))) {
        snprintf(error, error_size, "No random numbers available");
        code = EIO;
    } else {
        t->fd = fd;
        for (size_t i = 0; i < length; i++)
            t->host[i] = host[i] >= 'A' && host[i] <= 'Z' ? (char)(host[i] + 32) : host[i];
        tls_set_options(t, options);
        t->deadline = now_ms() + t->options.timeout_ms;
        bool address = inet_pton(AF_INET, t->host, t->verifier.ip) == 1;
        t->verifier.host = address ? NULL : t->host;
        configure(t, store);
        br_ssl_engine_inject_entropy(&t->client.eng, seed, sizeof(seed));
        tls_wipe(seed, sizeof(seed));
        /* The name indication must not contain addresses (RFC 6066). */
        int result = br_ssl_client_reset(&t->client, address ? NULL : t->host, 0) ? 0 : fail(t, EPROTO);
        if (!result) result = pump(t, BR_SSL_SENDAPP);
        if (result == 1) result = fail(t, ECONNRESET);
        if (!result) {
            uint16_t suite = t->client.eng.session.cipher_suite;
            for (int i = 0; i < SUITES; i++)
                if (suites[i].id == suite)
                    snprintf(t->cipher, sizeof(t->cipher), "TLS 1.2, %s", suites[i].name);
            t->deadline = 0;
            free(t->verifier.leaf);
            free(t->verifier.anchors);
            t->verifier.leaf = NULL;
            t->verifier.anchors = NULL;
            t->verifier.minimal.trust_anchors = NULL;
            t->verifier.minimal.trust_anchors_num = 0;
            return t;
        }
        code = explain(t, error, error_size);
        /* Tell the server why, without waiting for it. */
        while (br_ssl_engine_current_state(&t->client.eng) & BR_SSL_SENDREC) {
            size_t size;
            unsigned char *buf = br_ssl_engine_sendrec_buf(&t->client.eng, &size);
            ssize_t n = send(fd, buf, size, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n <= 0) break;
            br_ssl_engine_sendrec_ack(&t->client.eng, (size_t)n);
        }
        destroy(t);
        errno = code;
        return NULL;
    }
    if (t) {
        free(t->verifier.anchors);
        free(t);
    }
    close(fd);
    errno = code;
    return NULL;
}

tls *tls_connect(int fd, const char *host, int timeout_ms, char *error, size_t error_size)
{
    struct tls_options options = {.timeout_ms = timeout_ms};
    return tls_connect_with(fd, host, &options, error, error_size);
}

ssize_t tls_read(tls *t, void *buf, size_t n)
{
    size_t size;
    if (n == 0) return 0;
    int result = pump(t, BR_SSL_RECVAPP);
    if (result) return result < 0 ? -1 : 0;
    const unsigned char *data = br_ssl_engine_recvapp_buf(&t->client.eng, &size);
    if (size > n) size = n;
    memcpy(buf, data, size);
    br_ssl_engine_recvapp_ack(&t->client.eng, size);
    return (ssize_t)size;
}

ssize_t tls_write(tls *t, const void *buf, size_t n)
{
    const uint8_t *p = buf;
    size_t left = n, size;
    while (left) {
        int result = pump(t, BR_SSL_SENDAPP);
        if (result) return result < 0 ? -1 : fail(t, EPIPE);
        unsigned char *to = br_ssl_engine_sendapp_buf(&t->client.eng, &size);
        if (size > left) size = left;
        memcpy(to, p, size);
        br_ssl_engine_sendapp_ack(&t->client.eng, size);
        p += size;
        left -= size;
    }
    br_ssl_engine_flush(&t->client.eng, 0);
    int result = pump(t, 0);
    if (result) return result < 0 ? -1 : fail(t, EPIPE);
    return (ssize_t)n;
}

bool tls_idle(tls *t)
{
    unsigned state = br_ssl_engine_current_state(&t->client.eng);
    struct pollfd p = {.fd = t->fd, .events = POLLIN};
    return !t->error && (state & BR_SSL_SENDAPP) && !(state & (BR_SSL_RECVAPP | BR_SSL_CLOSED)) &&
           poll(&p, 1, 0) == 0;
}

void tls_close(tls *t)
{
    if (!t) return;
    if (!t->error) {
        /* Say goodbye, but do not let a dead peer hold us up for long. */
        t->options = (struct tls_options){.timeout_ms = WAIT_SLICE_MS};
        t->deadline = now_ms() + WAIT_SLICE_MS;
        size_t size;
        while (br_ssl_engine_recvapp_buf(&t->client.eng, &size))
            br_ssl_engine_recvapp_ack(&t->client.eng, size);    /* else no close_notify */
        br_ssl_engine_close(&t->client.eng);
        pump(t, 0);
    }
    destroy(t);
}

const char *tls_cipher(const tls *t) { return t->cipher; }
const char *tls_subject(const tls *t) { return t->verifier.info.subject; }
const char *tls_issuer(const tls *t) { return t->verifier.info.issuer; }
