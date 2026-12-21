/* Unit tests of lib/cmd, then the behaviour tests of the programs (run.py). */
#include <cmd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int passed, failed;

static void check(const char *file, int line, bool good, const char *what)
{
    if (good) {
        passed++;
        return;
    }
    failed++;
    printf("%s:%d: FAILED %s\n", file, line, what);
}
#define CHECK(x) check(__FILE__, __LINE__, (x), #x)

static bool hex_is(const uint8_t *data, size_t n, const char *want)
{
    char text[129] = "";
    for (size_t i = 0; i < n && i < 64; i++) sprintf(text + 2 * i, "%02x", data[i]);
    return !strcmp(text, want);
}

static void test_hashes(void)
{
    struct cmd_md5 m;
    struct cmd_sha256 s;
    uint8_t out[64];
    char million[1000];
    memset(million, 'a', sizeof(million));

    cmd_md5_init(&m);                                   /* RFC 1321 */
    cmd_md5_final(&m, out);
    CHECK(hex_is(out, 16, "d41d8cd98f00b204e9800998ecf8427e"));
    cmd_md5_init(&m);
    cmd_md5_update(&m, "message ", 8);
    cmd_md5_update(&m, "digest", 6);
    cmd_md5_final(&m, out);
    CHECK(hex_is(out, 16, "f96b697d7cb7938d525a2f31aaf161d0"));

    cmd_sha256_init(&s);                                /* FIPS 180-2 */
    cmd_sha256_update(&s, "abc", 3);
    cmd_sha256_final(&s, out);
    CHECK(hex_is(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    cmd_sha256_init(&s);
    for (int i = 0; i < 1000; i++) cmd_sha256_update(&s, million, sizeof(million));
    cmd_sha256_final(&s, out);
    CHECK(hex_is(out, 32, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

    cmd_pbkdf2_sha256("passwd", 6, "salt", 4, 1, out, 64);      /* RFC 7914 */
    CHECK(hex_is(out, 64, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                          "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783"));

    char hash[160];
    CHECK(cmd_password_hash("geheim \xc3\xa4", hash, sizeof(hash)));
    CHECK(!strncmp(hash, "$pbkdf2-sha256$", 15));
    CHECK(cmd_password_matches("geheim \xc3\xa4", hash));
    CHECK(!cmd_password_matches("geheim", hash));
    CHECK(!cmd_password_matches("", ""));
    CHECK(!cmd_password_matches("", "!"));
    CHECK(!cmd_password_matches("x", "$pbkdf2-sha256$0$MDEy$MDEy"));
    CHECK(!cmd_password_matches("x", "$pbkdf2-sha256$99999999999$MDEy$MDEy"));
    CHECK(!cmd_password_matches("x", "$pbkdf2-sha256$10$MDEy$"));
    CHECK(!cmd_password_matches("x", "$pbkdf2-sha256$10$MDEy"));
}

static bool mode_is(const char *text, mode_t old, bool dir, mode_t want)
{
    mode_t mode;
    return cmd_parse_mode(text, old, dir, 022, &mode) && mode == want;
}

static void test_modes(void)
{
    char s[11];
    mode_t mode;
    CHECK(mode_is("644", 0, false, 0644));
    CHECK(mode_is("4755", 0, false, 04755));
    CHECK(mode_is("u+x", 0644, false, 0744));
    CHECK(mode_is("+x", 0644, false, 0755));
    CHECK(mode_is("a+w", 0444, false, 0666));
    CHECK(mode_is("+w", 0444, false, 0644));            /* the umask counts */
    CHECK(mode_is("go-rwx", 0777, false, 0700));
    CHECK(mode_is("u=rw,go=r", 0777, false, 0644));
    CHECK(mode_is("a+X", 0644, false, 0644));
    CHECK(mode_is("a+X", 0644, true, 0755));
    CHECK(mode_is("a+X", 0744, false, 0755));
    CHECK(mode_is("g=u", 0640, false, 0660));
    CHECK(mode_is("u+s,+t", 0755, true, 05755));
    CHECK(!cmd_parse_mode("8", 0, false, 0, &mode));
    CHECK(!cmd_parse_mode("77777", 0, false, 0, &mode));
    CHECK(!cmd_parse_mode("u+q", 0, false, 0, &mode));
    CHECK(!cmd_parse_mode("", 0, false, 0, &mode));
    CHECK(!strcmp(cmd_mode_string(s, S_IFDIR | 01777), "drwxrwxrwt"));
    CHECK(!strcmp(cmd_mode_string(s, S_IFREG | 04711), "-rws--x--x"));
}

static void test_numbers(void)
{
    char s[16];
    long long n;
    double d;
    CHECK(!strcmp(cmd_human(s, 0), "0"));
    CHECK(!strcmp(cmd_human(s, 1023), "1023"));
    CHECK(!strcmp(cmd_human(s, 1536), "1.5K"));
    CHECK(!strcmp(cmd_human(s, 20ull << 20), "20M"));
    CHECK(strlen(cmd_human(s, ~0ull)) < 6);
    CHECK(cmd_number("-5", -10, 10, &n) && n == -5);
    CHECK(!cmd_number("11", -10, 10, &n));
    CHECK(!cmd_number("5x", 0, 10, &n));
    CHECK(!cmd_number("", 0, 10, &n));
    CHECK(!cmd_number("99999999999999999999", 0, 1ll << 62, &n));
    CHECK(cmd_size("10k", &n) && n == 10240);
    CHECK(cmd_size("2M", &n) && n == 2 << 20);
    CHECK(!cmd_size("9999999999G", &n));
    CHECK(cmd_duration("1.5", &d) && d == 1.5);
    CHECK(cmd_duration("2m", &d) && d == 120);
    CHECK(!cmd_duration("-1", &d));
    CHECK(cmd_signal_number("TERM") == 15 && cmd_signal_number("SIGKILL") == 9 && cmd_signal_number("2") == 2);
    CHECK(cmd_signal_number("NOPE") == -1 && cmd_signal_number("999") == -1);
}

static bool date_is(const char *text, long long want)
{
    struct timespec t;
    return cmd_parse_date(text, &t) && t.tv_sec == want;
}

static void test_dates(void)
{
    struct timespec t;
    setenv("TZ", "UTC0", 1);
    tzset();
    CHECK(date_is("2026-01-31 12:00", 1769860800));
    CHECK(date_is("2026-01-31 12:00:30Z", 1769860830));
    CHECK(date_is("2026-01-31T12:00:30Z", 1769860830));
    CHECK(date_is("1970-01-01", 0));
    CHECK(date_is("2024-02-29", 1709164800));
    CHECK(date_is("@1700000000", 1700000000));
    CHECK(!cmd_parse_date("2026-02-30", &t));
    CHECK(!cmd_parse_date("2026-13-01", &t));
    CHECK(!cmd_parse_date("2026-01-01 25:00", &t));
    CHECK(!cmd_parse_date("nonsense", &t));
    CHECK(!cmd_parse_date("", &t));
}

static void test_text(void)
{
    const char *s = "a\xc3\xa9\xe6\x97\xa5\xff";
    const char *p = s, *end = s + strlen(s);
    char out[4];
    CHECK(cmd_utf8_next(&p, end) == 'a');
    CHECK(cmd_utf8_next(&p, end) == 0xe9);
    CHECK(cmd_utf8_next(&p, end) == 0x65e5);
    CHECK(cmd_utf8_next(&p, end) == 0xfffd && p == end);
    p = "\xc0\x80";                                     /* overlong */
    CHECK(cmd_utf8_next(&p, p + 2) == 0xfffd);
    p = "\xed\xa0\x80";                                 /* surrogate */
    CHECK(cmd_utf8_next(&p, p + 3) == 0xfffd);
    p = "\xe6\x97";                                     /* cut off */
    CHECK(cmd_utf8_next(&p, p + 2) == 0xfffd);
    CHECK(cmd_utf8_put(out, 0x1f600) == 4 && !memcmp(out, "\xf0\x9f\x98\x80", 4));
    CHECK(cmd_text_width("a\xc3\xa9\xe6\x97\xa5", 6) == 4);
    CHECK(cmd_match("*.c", "main.c", 0));
    CHECK(!cmd_match("*.c", "main.h", 0));
    CHECK(cmd_match("[a-c]?[!x]", "bzy", 0));
    CHECK(!cmd_match("[a-c]?[!x]", "bzx", 0));
    CHECK(cmd_match("[[:digit:]]*", "7up", 0));
    CHECK(cmd_match("\\*", "*", 0) && !cmd_match("\\*", "a", 0));
    CHECK(!cmd_match("*", ".hidden", CMD_MATCH_PERIOD));
    CHECK(!cmd_match("a*b", "a/b", CMD_MATCH_PATHNAME) && cmd_match("a*b", "a/b", 0));
    CHECK(cmd_match("ABC*", "abcd", CMD_MATCH_NOCASE));
    CHECK(cmd_match("[", "[", 0) && cmd_match("[a", "[a", 0));
    /* Many stars must not take exponential time. */
    CHECK(!cmd_match("*a*a*a*a*a*a*a*a*a*a*a*a*b", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 0));
    CHECK(!strcmp(cmd_basename("/a/b"), "b") && !strcmp(cmd_basename("x"), "x"));
}

static void test_options(void)
{
    char *argv[] = {"x", "file", "-ab", "-n", "5", "--size=3", "-7", "--", "-c", NULL};
    char seen[64] = "";
    int c, argc = 9;
    while ((c = cmd_getopt(argc, argv, "abn:s:c#", "size:s")) != -1)
        sprintf(seen + strlen(seen), "%c%s,", c, cmd_optarg ? cmd_optarg : "");
    CHECK(!strcmp(seen, "a,b,n5,s3,#7,"));
    CHECK(argc - cmd_optind == 2 && !strcmp(argv[cmd_optind], "file") && !strcmp(argv[cmd_optind + 1], "-c"));
}

int main(int argc, char **argv)
{
    test_hashes();
    test_modes();
    test_numbers();
    test_dates();
    test_text();
    test_options();
    printf("lib/cmd: %d checks passed, %d failed\n", passed, failed);
    fflush(stdout);
    char **arguments = calloc(argc + 3, sizeof(*arguments));
    arguments[0] = getenv("PYTHON") ? getenv("PYTHON") : "python3";
    arguments[1] = "tests/host/shell/run.py";
    for (int i = 1; i < argc; i++) arguments[i + 1] = argv[i];
    pid_t pid = fork();
    int status = 1;
    if (pid == 0) {
        execvp(arguments[0], arguments);
        perror(arguments[0]);
        _exit(127);
    }
    if (pid < 0 || waitpid(pid, &status, 0) < 0) perror("run.py");
    free(arguments);
    return failed || status;
}
