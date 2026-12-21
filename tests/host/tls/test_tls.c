/* lib/tls against real servers (Python's ssl module, i.e. OpenSSL). */
#include "helper.h"
#include "internal.h"

#include <tls/tls.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/syscall.h>

/* The library asks time() for the date; this replaces the C library's. */
static int64_t clock_offset;
time_t time(time_t *out)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    time_t now = ts.tv_sec + clock_offset;
    if (out) *out = now;
    return now;
}

static char reason[512];
static int tcp(int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) perror("connect");
    return fd;
}
static tls *dial(const char *server, const char *host)
{
    reason[0] = 0;
    errno = 0;
    return tls_connect(tcp(port_of(server)), host, 5000, reason, sizeof(reason));
}
/* The handshake must fail, with this errno and these words in the message. */
static void refused(const char *server, const char *host, int code, const char *words)
{
    tls *t = dial(server, host);
    int error = errno;
    checks++;
    if (t || error != code || !strstr(reason, words)) {
        failures++;
        printf("FAILED: %s as %s: %s, errno %d, \"%s\"\n", server, host, t ? "accepted" : "refused",
               error, reason);
    }
    tls_close(t);
}
static void accepted(const char *server, const char *host)
{
    tls *t = dial(server, host);
    char buf[16];
    checks++;
    if (!t || tls_write(t, "ECHO 5\nhello", 12) != 12 || tls_read(t, buf, sizeof(buf)) != 5 ||
        memcmp(buf, "hello", 5)) {
        failures++;
        printf("FAILED: %s as %s: \"%s\"\n", server, host, reason);
    }
    tls_close(t);
}
static bool say(tls *t, const char *text) { return tls_write(t, text, strlen(text)) == (ssize_t)strlen(text); }

static void test_crypto(void)
{
    uint8_t out[64], expected[64];
    static const uint8_t abc[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
    tls_sha256("abc", 3, out);
    CHECK(!memcmp(out, abc, 32));
    char path[300];
    snprintf(path, sizeof(path), "%s/abc", test_dir);
    FILE *f = fopen(path, "w");
    for (int i = 0; i < 200000; i++) fputc(i % 251, f);
    fclose(f);
    uint8_t *data = malloc(200000);
    for (int i = 0; i < 200000; i++) data[i] = (uint8_t)(i % 251);
    tls_sha256(data, 200000, expected);
    free(data);
    CHECK(tls_sha256_file(path, out) && !memcmp(out, expected, 32));
    CHECK(!tls_sha256_file("/nonexistent", out) && errno == ENOENT);
    CHECK(!tls_sha256_file(test_dir, out));

#define HEX(dst, text) \
    for (size_t i_ = 0; i_ < (sizeof(text) - 1) / 2; i_++) sscanf((text) + 2 * i_, "%2hhx", (dst) + i_)
    /* RFC 7914, section 11 */
    HEX(expected, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                  "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    tls_pbkdf2("passwd", 6, (const uint8_t *)"salt", 4, 1, out, 64);
    CHECK(!memcmp(out, expected, 64));
    HEX(expected, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
                  "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
    tls_pbkdf2("Password", 8, (const uint8_t *)"NaCl", 4, 80000, out, 64);
    CHECK(!memcmp(out, expected, 64));
    tls_pbkdf2("Password", 8, (const uint8_t *)"NaCl", 4, 80000, out, 33);
    CHECK(!memcmp(out, expected, 33));

    /* RFC 6979, A.2.5: P-256, SHA-256, message "sample" */
    uint8_t key[65] = {4}, signature[64], hash[32];
    HEX(key + 1, "60FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6"
                 "7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299");
    HEX(signature, "EFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716"
                   "F7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8");
    tls_sha256("sample", 6, hash);
    CHECK(tls_verify_p256(key, hash, signature));
    for (int i = 0; i < 64; i++) {
        signature[i] ^= 1;
        CHECK(!tls_verify_p256(key, hash, signature));
        signature[i] ^= 1;
    }
    hash[31] ^= 1;
    CHECK(!tls_verify_p256(key, hash, signature));
    hash[31] ^= 1;
    key[64] ^= 1;                       /* not on the curve */
    CHECK(!tls_verify_p256(key, hash, signature));
    key[64] ^= 1;
    key[0] = 2;
    CHECK(!tls_verify_p256(key, hash, signature));
    memset(signature, 0, sizeof(signature));
    key[0] = 4;
    CHECK(!tls_verify_p256(key, hash, signature));
}

static char *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *data = malloc(1 << 20);
    *size = fread(data, 1, 1 << 20, f);
    fclose(f);
    return data;
}

static void test_store(void)
{
    struct trust_store store = {0};
    size_t size;
    char *pem = slurp("assets/dist/Certificates/ca.pem", &size);
    CHECK(pem != NULL);
    if (!pem) return;
    const char *count = strstr(pem, "# Certificates: ");
    CHECK(trust_parse(&store, pem, size));
    CHECK(count && store.count == strtoul(count + 16, NULL, 10) && store.count > 100);
    size_t conditional = 0;
    for (size_t i = 0; i < store.count; i++)
        if (store.roots[i].distrust_after) {
            conditional++;
            CHECK(store.roots[i].distrust_after > 1577836800);
        }
    CHECK(conditional >= 1 && conditional < 20);
    trust_free(&store);
    /* Damaged text: skipped or refused, never a crash. */
    srand(1);
    char *copy = malloc(size);
    for (int round = 0; round < 60; round++) {
        memcpy(copy, pem, size);
        for (int i = 0; i < 200; i++) copy[(size_t)rand() % size] = (char)rand();
        trust_parse(&store, copy, round % 2 ? size : (size_t)rand() % size);
        trust_free(&store);
    }
    CHECK(!trust_parse(&store, "", 0));
    CHECK(!trust_parse(&store, "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n", 58));
    trust_free(&store);
    free(copy);
    free(pem);
}

static void test_certificate(void)
{
    char path[300];
    size_t size;
    struct cert_info info;
    const uint8_t local[4] = {127, 0, 0, 1}, other[4] = {127, 0, 0, 2};
    CHECK(cert_time("700101000000Z", 13) == 0 && cert_time("20240229120001Z", 15) == 1709208001);
    CHECK(cert_time("491231235959Z", 13) == 2524607999 && cert_time("20241301000000Z", 15) == -1);
    CHECK(cert_time("2024010100000Z", 14) == -1 && cert_time("20240101000000+", 15) == -1);
    snprintf(path, sizeof(path), "%s/good.der", test_dir);
    uint8_t *der = (uint8_t *)slurp(path, &size);
    CHECK(der && cert_parse(der, size, local, &info));
    if (!der) return;
    CHECK(!strcmp(info.subject, "CN=good.test, O=Good, Inc., C=XX"));
    CHECK(!strcmp(info.issuer, "CN=Test Intermediate, O=MiniOS Test"));
    CHECK(info.ip_match && info.server_auth && !info.self_issued);
    CHECK(info.not_before < time(NULL) && info.not_after > time(NULL));
    CHECK(cert_parse(der, size, other, &info) && !info.ip_match);
    for (size_t n = 0; n < size; n++) {
        uint8_t *exact = malloc(n ? n : 1);     /* so that ASan sees every overrun */
        memcpy(exact, der, n);
        CHECK(!cert_parse(exact, n, local, &info));
        free(exact);
    }
    srand(2);
    uint8_t *copy = malloc(size);
    for (int round = 0; round < 200000; round++) {
        memcpy(copy, der, size);
        for (int i = rand() % 6; i >= 0; i--) copy[(size_t)rand() % size] = (uint8_t)rand();
        if (cert_parse(copy, size, local, &info))
            if (strlen(info.subject) >= sizeof(info.subject)) CHECK(!"length");
    }
    free(copy);
    free(der);
}

static void test_verification(void)
{
    accepted("good", "good.test");
    accepted("good", "GOOD.test.");
    accepted("good", "a.wild.test");
    accepted("good", "127.0.0.1");
    accepted("good-ec", "good.test");
    accepted("retired-old", "good.test");
    refused("good", "a.b.wild.test", EACCES, "does not belong to a.b.wild.test but to: CN=good.test");
    refused("good", "wild.test", EACCES, "does not belong to");
    refused("good", "good.test.evil.example", EACCES, "does not belong to");
    refused("good", "127.0.0.2", EACCES, "does not belong to 127.0.0.2");
    refused("other", "good.test", EACCES, "does not belong to good.test but to: CN=other.test");
    refused("other", "127.0.0.1", EACCES, "does not belong to");
    refused("expired", "good.test", EACCES, "expired on ");
    refused("future", "good.test", EACCES, "is not valid before ");
    refused("stale-chain", "good.test", EACCES, "vouches for good.test has expired");
    refused("self", "good.test", EACCES, "self-signed");
    refused("rogue", "good.test", EACCES, "unknown authority: CN=Rogue Root");
    refused("forged", "good.test", EACCES, "");
    refused("not-ca", "good.test", EACCES, "not an authority");
    refused("client-only", "good.test", EACCES, "not meant for servers");
    refused("sha1", "good.test", EACCES, "outdated");
    refused("weak", "good.test", EACCES, "outdated");
    refused("retired-new", "good.test", EACCES, "unknown authority: CN=Retired Root");
    clock_offset = -time(NULL) + 1000;
    refused("good", "good.test", EACCES, "The date of this computer (1970-01-01) is wrong");
    clock_offset = 0;
    accepted("good", "good.test");
}

static void test_protocol(void)
{
    static const char *const suites[] = {
        "ECDHE-ECDSA-CHACHA20-POLY1305", "ECDHE-RSA-CHACHA20-POLY1305", "ECDHE-ECDSA-AES128-GCM-SHA256",
        "ECDHE-RSA-AES128-GCM-SHA256", "ECDHE-ECDSA-AES256-GCM-SHA384", "ECDHE-RSA-AES256-GCM-SHA384"};
    for (int i = 0; i < 6; i++) {
        accepted(suites[i], "good.test");
        tls *t = dial(suites[i], "good.test");
        CHECK(t && !strncmp(tls_cipher(t), "TLS 1.2, ", 9) && !strcmp(tls_cipher(t) + 9, suites[i]));
        tls_close(t);
    }
    refused("cbc", "good.test", EPROTO, "refuses TLS 1.2 with modern encryption");
    refused("rsa-kx", "good.test", EPROTO, "refuses TLS 1.2 with modern encryption");
    refused("tls13", "good.test", EPROTO, "refuses TLS 1.2");
    refused("tls11", "good.test", EPROTO, "");
    refused("garbage", "good.test", EPROTO, "");
    refused("http", "good.test", EPROTO, "does not speak TLS");
    refused("hangup", "good.test", ECONNRESET, "closed the connection");
    refused("good", "", EINVAL, "Invalid host name");

    tls *t = dial("good", "good.test");
    char buf[64];
    CHECK(t && !strcmp(tls_subject(t), "CN=good.test, O=Good, Inc., C=XX"));
    CHECK(t && !strcmp(tls_issuer(t), "CN=Test Intermediate, O=MiniOS Test"));
    CHECK(t && tls_idle(t) && say(t, "SNI\n") && tls_read(t, buf, sizeof(buf)) == 10);
    CHECK(!memcmp(buf, "good.test\n", 10));
    CHECK(t && tls_idle(t));
    /* Proper end, then again. */
    CHECK(say(t, "BYE\n") && tls_read(t, buf, 4) == 4 && !memcmp(buf, "last", 4) && !tls_idle(t));
    CHECK(tls_read(t, buf, sizeof(buf)) == 6 && tls_read(t, buf, 1) == 0 && tls_read(t, buf, 1) == 0);
    CHECK(!tls_idle(t) && tls_write(t, "x", 1) == -1);
    tls_close(t);
    /* Cut off: the data arrives, then an error instead of the end. */
    t = dial("good", "good.test");
    CHECK(t && say(t, "CUT\n") && tls_read(t, buf, sizeof(buf)) == 7);
    CHECK(tls_read(t, buf, sizeof(buf)) == -1 && errno == ECONNRESET);
    CHECK(tls_read(t, buf, sizeof(buf)) == -1 && errno == ECONNRESET);
    tls_close(t);
    /* Addresses are not sent as server names. */
    t = dial("good", "127.0.0.1");
    CHECK(t && say(t, "SNI\n") && tls_read(t, buf, sizeof(buf)) == 2 && buf[0] == '-');
    tls_close(t);
    /* The server wants to renegotiate: refused.  OpenSSL then gives up; other
     * servers go on with the old keys. */
    t = dial("reneg", "good.test");
    CHECK(t && say(t, "hello\n"));
    close(tcp(port_of("reneg-now")));
    ssize_t n = t ? tls_read(t, buf, sizeof(buf)) : 99;
    if (getenv("KEEP")) printf("renegotiation: read %zd, errno %d\n", n, errno);
    CHECK(n <= 0 || (n == 11 && !memcmp(buf, "still here\n", 11)));
    tls_close(t);
}

static void test_bulk(void)
{
    enum { SIZE = 3000000 };
    char command[64];
    uint8_t *data = malloc(SIZE), *back = malloc(SIZE);
    for (int i = 0; i < SIZE; i++) data[i] = (uint8_t)(i * 7 + i / 1000);
    tls *t = dial("good-ec", "good.test");
    snprintf(command, sizeof(command), "ECHO %d\n", SIZE);
    CHECK(t && say(t, command) && tls_write(t, data, SIZE) == SIZE);
    size_t got = 0;
    for (ssize_t n; t && got < SIZE && (n = tls_read(t, back + got, SIZE - got)) > 0;) got += (size_t)n;
    CHECK(got == SIZE && !memcmp(data, back, SIZE));
    tls_close(t);
    free(data);
    free(back);
}

static int patience;
static bool keep_waiting(void *context) { return ++*(int *)context < 3; }
static int64_t millis(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void test_timeouts(void)
{
    int64_t start = millis();
    tls *t = tls_connect(tcp(port_of("silent")), "good.test", 300, reason, sizeof(reason));
    CHECK(!t && errno == ETIMEDOUT && strstr(reason, "did not answer in time"));
    CHECK(millis() - start >= 290 && millis() - start < 2000);
    struct tls_options options = {.timeout_ms = 10000, .keep_waiting = keep_waiting, .context = &patience};
    start = millis();
    t = tls_connect_with(tcp(port_of("silent")), "good.test", &options, reason, sizeof(reason));
    CHECK(!t && errno == ECANCELED && patience == 3 && millis() - start < 3000);
    t = tls_connect(tcp(port_of("good")), "good.test", 5000, reason, sizeof(reason));
    char c;
    options = (struct tls_options){.timeout_ms = 200};
    CHECK(t != NULL);
    if (!t) return;
    tls_set_options(t, &options);
    start = millis();
    CHECK(tls_read(t, &c, 1) == -1 && errno == ETIMEDOUT && millis() - start < 2000);
    tls_close(t);
    tls_close(NULL);
}

/* A man in the middle that changes one byte of the conversation. */
struct relay {
    int client, server, direction;
    long position;
};
static void *relay_thread(void *arg)
{
    struct relay *r = arg;
    long seen[2] = {0, 0};
    for (;;) {
        struct pollfd p[2] = {{r->client, POLLIN, 0}, {r->server, POLLIN, 0}};
        uint8_t buf[4096];
        if (poll(p, 2, 10000) <= 0) break;
        int from = p[0].revents ? 0 : 1;
        ssize_t n = read(p[from].fd, buf, sizeof(buf));
        if (n <= 0) break;
        if (from == r->direction && r->position >= seen[from] && r->position < seen[from] + n)
            buf[r->position - seen[from]] ^= (uint8_t)(1 << (r->position % 8));
        seen[from] += n;
        if (send(p[!from].fd, buf, (size_t)n, MSG_NOSIGNAL) != n) break;
    }
    shutdown(r->client, SHUT_RDWR);
    shutdown(r->server, SHUT_RDWR);
    close(r->server);
    close(r->client);
    return NULL;
}
static void test_tampering(void)
{
    int refusals = 0;
    srand(3);
    for (int round = 0; round < 150; round++) {
        int pair[2];
        socketpair(AF_UNIX, SOCK_STREAM, 0, pair);
        struct relay r = {pair[1], tcp(port_of(round % 2 ? "good" : "good-ec")), round / 2 % 2, 0};
        r.position = rand() % (r.direction ? (round % 2 ? 2400 : 1000) : 320);
        pthread_t thread;
        pthread_create(&thread, NULL, relay_thread, &r);
        tls *t = tls_connect(pair[0], "good.test", 700, reason, sizeof(reason));
        if (t) {
            char buf[32];
            ssize_t n = say(t, "ECHO 26\nabcdefghijklmnopqrstuvwxyz") ? tls_read(t, buf, sizeof(buf)) : -1;
            if (n < 0) refusals++;
            else CHECK(n == 26 && !memcmp(buf, "abcdefghijklmnopqrstuvwxyz", 26));
        } else {
            CHECK(reason[0]);
            refusals++;
        }
        tls_close(t);
        pthread_join(thread, NULL);
    }
    CHECK(refusals > 120);
}

static void *many_thread(void *arg)
{
    accepted("good-ec", "good.test");
    return arg;
}
static int open_descriptors(void)
{
    int count = 0;
    for (int fd = 0; fd < 256; fd++) count += fcntl(fd, F_GETFD) >= 0;
    return count;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    start_servers("tests/host/tls/testserver.py");
    /* Without a store nothing can be trusted (not cached, so it is found later). */
    char path[400], away[400];
    snprintf(path, sizeof(path), "%s%s", test_dir, TLS_TRUST_STORE);
    snprintf(away, sizeof(away), "%s.away", path);
    rename(path, away);
    refused("good", "good.test", ENOENT, "can not be opened");
    rename(away, path);
    pthread_t threads[4];
    for (int i = 0; i < 4; i++) pthread_create(&threads[i], NULL, many_thread, NULL);
    for (int i = 0; i < 4; i++) pthread_join(threads[i], NULL);
    int descriptors = open_descriptors();
    static const struct {
        const char *name;
        void (*run)(void);
    } tests[] = {{"crypto", test_crypto}, {"store", test_store}, {"certificate", test_certificate},
                 {"verification", test_verification}, {"protocol", test_protocol}, {"bulk", test_bulk},
                 {"timeouts", test_timeouts}, {"tampering", test_tampering}};
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (argc > 1 && strcmp(argv[argc - 1], tests[i].name)) continue;
        printf("%s\n", tests[i].name);
        tests[i].run();
    }
    CHECK(open_descriptors() == descriptors);
    return finish();
}
