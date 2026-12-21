#define _GNU_SOURCE
#include "test.h"
#include <dlfcn.h>
#include <grp.h>
#include <pwd.h>

int ml_crypt_verify(const char *, const char *);
char *ml_crypt_r(const char *, const char *, char *);
char *ml_crypt_gensalt(const char *, unsigned long, char *);
void ml_pbkdf2_hmac_sha256(const void *, size_t, const void *, size_t, uint32_t, uint8_t *, size_t);
struct sha { uint64_t words[40]; };
void ml_sha256_init(struct sha *), ml_sha512_init(struct sha *);
void ml_sha256_update(struct sha *, const void *, size_t), ml_sha512_update(struct sha *, const void *, size_t);
void ml_sha256_final(struct sha *, uint8_t *), ml_sha512_final(struct sha *, uint8_t *);
struct passwd *ml_getpwnam(const char *), *ml_getpwuid(uid_t);
struct group *ml_getgrnam(const char *);
int ml_getpwnam_r(const char *, struct passwd *, char *, size_t, struct passwd **);
void *ml_fmemopen(void *, size_t, const char *);
struct passwd *ml_fgetpwent(void *);
struct group *ml_fgetgrent(void *);
int ml_putpwent(const struct passwd *, void *);
int ml_fclose(void *);

static const char *hex(const uint8_t *p, size_t n)
{
    static char s[200];
    for (size_t i = 0; i < n; i++) sprintf(s + 2 * i, "%02x", p[i]);
    return s;
}
TEST(sha_vectors)
{
    /* From FIPS 180-4 and RFC 7914. */
    uint8_t d[64];
    struct sha s;
    ml_sha256_init(&s), ml_sha256_update(&s, "abc", 3), ml_sha256_final(&s, d);
    CHECK(!strcmp(hex(d, 32), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    ml_sha512_init(&s), ml_sha512_update(&s, "abc", 3), ml_sha512_final(&s, d);
    CHECK(!strcmp(hex(d, 64), "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                  "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
    ml_sha256_init(&s);
    for (int i = 0; i < 1000000;) {
        char a[200];
        int n = 1 + (int)below(200);
        if (n > 1000000 - i) n = 1000000 - i;
        memset(a, 'a', sizeof(a));
        ml_sha256_update(&s, a, (size_t)n);
        i += n;
    }
    ml_sha256_final(&s, d);
    CHECK(!strcmp(hex(d, 32), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    ml_pbkdf2_hmac_sha256("passwd", 6, "salt", 4, 1, d, 64);
    CHECK(!strcmp(hex(d, 64), "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                  "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783"));
    ml_pbkdf2_hmac_sha256("Password", 8, "NaCl", 4, 80000, d, 32);
    CHECK(!strcmp(hex(d, 32), "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"));
}
TEST(crypt_hashes)
{
    static const char *const stored[][2] = {
        /* the examples of the SHA-crypt specification */
        { "Hello world!", "$6$saltstring$svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLiBFdcbYEdFCoEOfaS35inz1" },
        { "Hello world!", "$6$rounds=10000$saltstringsaltst$OW1/O6BYHV6BcXZu8QVeXbDWra3Oeqh0sbHbbMCVNSnCM/UrjmM0Dp8vOuZeHBy/YTBmSK6H9qs/y3RnOaw5v." },
        { "the minimum number is still observed", "$6$rounds=1000$roundstoolow$kUMsbe306n21p9R.FRkW3IGn.S9NPN0x50YhH1xhLsPuWGsUSklZt58jaTfF4ZEQpyUNGc0dqbpBYYBaHHrsX." },
    };
    for (size_t i = 0; i < 3; i++) {
        CHECK(ml_crypt_verify(stored[i][0], stored[i][1]), "%s", stored[i][1]);
        CHECK(!ml_crypt_verify("Hello world", stored[i][1]));
    }
    char a[256], b[256];
    void *lib = dlopen("libcrypt.so.1", RTLD_NOW);
    char *(*crypt)(const char *, const char *) = lib ? (char *(*)(const char *, const char *))dlsym(lib, "crypt") : NULL;
    for (int i = 0; crypt && i < 40; i++) {                    /* against the library of this machine */
        char key[100];
        size_t n = below(99);
        for (size_t k = 0; k < n; k++) key[k] = (char)(1 + below(255));
        key[n] = 0;
        ml_crypt_gensalt("$6$", i & 1 ? 1000 + below(3000) : 0, a);
        char *x = crypt(key, a), *y = ml_crypt_r(key, a, b);
        CHECK(x && y && !strcmp(x, y), "%s: %s %s", a, x, y);
    }
    CHECK(ml_crypt_r("", ml_crypt_gensalt(NULL, 0, a), b) == b && !strncmp(b, "$pbkdf2-sha256$60000$", 21));
    CHECK(ml_crypt_verify("", b) && !ml_crypt_verify("x", b));
    /* python3: hashlib.pbkdf2_hmac("sha256", "пароль".encode(), b"0123456789abcdef", 29000) */
    const char *known = "$pbkdf2-sha256$29000$MDEyMzQ1Njc4OWFiY2RlZg$pfOakSj.7N.SUlx4/hl.tJuY0wH55kwgJcnCxJPJQKw";
    CHECK(ml_crypt_verify("пароль", known));
    static const char *const never[] = { "*", "!", "x", "!$6$a$b", "$6$", "$pbkdf2-sha256$", "$pbkdf2-sha256$0$aa$",
        "$pbkdf2-sha256$99999999999$aa$aa", "$pbkdf2-sha256$1$a$b", "$pbkdf2-sha256$1$aa", "$1$a$b", "$6$rounds=99999999999$a$b" };
    for (size_t i = 0; i < sizeof(never) / sizeof(*never); i++)
        CHECK(!ml_crypt_verify("", never[i]) && !ml_crypt_verify("a", never[i]), "%s", never[i]);
    CHECK(ml_crypt_verify("", "") && !ml_crypt_verify("a", ""));
}
TEST(users_files)
{
    struct passwd *a = getpwnam("root"), *b = ml_getpwnam("root");
    CHECK(a && b && a->pw_uid == b->pw_uid && !strcmp(a->pw_dir, b->pw_dir) && !strcmp(a->pw_shell, b->pw_shell));
    CHECK(ml_getpwuid(0) && !strcmp(ml_getpwuid(0)->pw_name, "root"));
    CHECK(!ml_getpwnam("no such user") && ml_getgrnam("root") && !ml_getpwuid(4242424));
    char small[8];
    struct passwd pw, *found;
    CHECK(ml_getpwnam_r("root", &pw, small, sizeof(small), &found) == ERANGE && !found);

    static char text[] = "# comment\n\nbroken\nnoid:x::5:g:h:s\nneg:x:-1:5:g:h:s\nbig:x:4294967296:1:::\n"
        ":x:0:0:::\nok:x:1000:1000:Full Name:/Users/ok:/System/Commands/sh\nmore:x:1:2:a:b:c:d\nlast:x:7:8:::";
    void *f = ml_fmemopen(text, sizeof(text) - 1, "r");
    b = ml_fgetpwent(f);
    CHECK(b && !strcmp(b->pw_name, "ok") && b->pw_uid == 1000 && !strcmp(b->pw_dir, "/Users/ok"));
    b = ml_fgetpwent(f);
    CHECK(b && !strcmp(b->pw_name, "last") && b->pw_gid == 8 && !*b->pw_shell);
    CHECK(!ml_fgetpwent(f));
    ml_fclose(f);

    static char groups[20000] = "wheel:x:10:a,b,,c\nempty:x:11:\nshort:x:12\nlarge:x:13:";
    for (int i = 0; i < 2000; i++) sprintf(groups + strlen(groups), "%su%d", i ? "," : "", i);
    f = ml_fmemopen(groups, strlen(groups), "r");
    struct group *g = ml_fgetgrent(f);
    CHECK(g && g->gr_gid == 10 && !strcmp(g->gr_mem[2], "c") && !g->gr_mem[3]);
    g = ml_fgetgrent(f);
    CHECK(g && !g->gr_mem[0]);
    g = ml_fgetgrent(f);
    CHECK(g && g->gr_gid == 12 && !g->gr_mem[0]);
    g = ml_fgetgrent(f);
    CHECK(g && !strcmp(g->gr_mem[1999], "u1999") && !g->gr_mem[2000]);
    ml_fclose(f);

    char out[300];
    f = ml_fmemopen(out, sizeof(out), "w");
    struct passwd evil = { "x", "x", 5, 5, "name\nroot2:x:0:0::/:/bin/sh", "/", "/" };
    CHECK(ml_putpwent(&evil, f) == -1);
    evil.pw_gecos = (char *)"Name";
    CHECK(ml_putpwent(&evil, f) == 0);
    ml_fclose(f);
    CHECK(!strcmp(out, "x:x:5:5:Name:/:/\n"), "%s", out);
}
