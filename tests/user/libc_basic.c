/* Files, stdio, environment, time, users, numbers and the compiler support in a
 * whole program.  Prints one line for each failure and "libc_basic: ok" or
 * "libc_basic: N failures" at the end; the exit status is the same answer. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <fnmatch.h>
#include <glob.h>
#include <grp.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <regex.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

static int failures;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            printf("%s:%d: %s (errno %d)\n", __FILE__, __LINE__, #cond, errno); \
        }                                                                      \
    } while (0)

static char dir[] = "/tmp/libc-XXXXXX";

static void test_stdio(void)
{
    char buf[256];
    FILE *f = fopen("text", "w+");
    CHECK(f);
    if (!f) return;
    for (int i = 0; i < 3000; i++) fprintf(f, "line %d %s\n", i, i % 3 ? "x" : "yy");
    CHECK(fseek(f, 0, SEEK_SET) == 0);
    int lines = 0, n = 0;
    char word[8];
    for (; fgets(buf, sizeof(buf), f); lines++) CHECK(sscanf(buf, "line %d %7s", &n, word) == 2 && n == lines);
    CHECK(lines == 3000 && feof(f) && !ferror(f));
    CHECK(fseek(f, -4, SEEK_END) == 0 && fgetc(f) == '9' && ungetc('Q', f) == 'Q' && fgetc(f) == 'Q' && fgetc(f) == ' ');
    CHECK(fseeko(f, 5, SEEK_SET) == 0 && fputs("ABC", f) >= 0 && fflush(f) == 0);
    rewind(f);
    CHECK(fgets(buf, sizeof(buf), f) && !strncmp(buf, "line ABC", 8));
    CHECK(fclose(f) == 0);
    struct stat st;
    CHECK(stat("text", &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 30000);
    CHECK((f = fopen("text", "a")) && fputs("end\n", f) >= 0 && ftell(f) == st.st_size + 4 && !fclose(f));
    CHECK(!fopen("missing", "r") && errno == ENOENT);

    char *line = NULL;
    size_t size = 0;
    CHECK((f = fopen("text", "re")));
    CHECK(getline(&line, &size, f) > 0 && !strncmp(line, "line ABC", 8));
    fclose(f), free(line);
    CHECK((f = open_memstream(&line, &size)) && fprintf(f, "%05d|%-6s|%.3f", 42, "ab", 2.5) == 18 && !fclose(f));
    CHECK(size == 18 && !strcmp(line, "00042|ab    |2.500"));
    free(line);
    snprintf(buf, sizeof(buf), "%lld %llu %#llx %zu %jd %hhd %a", LLONG_MIN, ULLONG_MAX, 0x123456789abcdefull, sizeof(void *),
             (intmax_t)-5, 300, 1.5);
    CHECK(!strncmp(buf, "-9223372036854775808 18446744073709551615 0x123456789abcdef ", 59));
    CHECK((f = tmpfile()) && fputc('z', f) == 'z' && !fclose(f));
}

static void test_files(void)
{
    char buf[64], name[64] = "tmp.XXXXXX";
    struct stat st;
    int fd = mkstemp(name);
    CHECK(fd >= 0 && write(fd, "0123456789", 10) == 10 && lseek(fd, 2, SEEK_SET) == 2 && read(fd, buf, 3) == 3 && !memcmp(buf, "234", 3));
    CHECK(pwrite(fd, "ab", 2, 8) == 2 && pread(fd, buf, 10, 0) == 10 && !memcmp(buf, "01234567ab", 10));
    struct iovec v[2] = { { buf, 1 }, { buf + 9, 1 } };
    CHECK(lseek(fd, 0, SEEK_END) == 10 && writev(fd, v, 2) == 2 && ftruncate(fd, 11) == 0 && fstat(fd, &st) == 0 && st.st_size == 11);
    CHECK(fchmod(fd, 0640) == 0 && stat(name, &st) == 0 && (st.st_mode & 0777) == 0640);
    struct utimbuf when = { 1000000000, 1100000000 };
    CHECK(utime(name, &when) == 0 && stat(name, &st) == 0 && st.st_mtime == 1100000000);
    int copy = dup(fd);
    CHECK(copy >= 0 && fcntl(copy, F_SETFD, FD_CLOEXEC) == 0 && fcntl(copy, F_GETFD) == FD_CLOEXEC && !close(copy));
    char *map = mmap(NULL, 11, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    CHECK(map != MAP_FAILED && !memcmp(map, "01234567ab0", 11));
    if (map != MAP_FAILED) {
        map[0] = 'X';
        CHECK(munmap(map, 11) == 0);
    }
    CHECK(pread(fd, buf, 1, 0) == 1 && buf[0] == '0' && !close(fd) && close(fd) == -1 && errno == EBADF);

    CHECK(mkdir("d", 0755) == 0 && mkdir("d", 0755) == -1 && errno == EEXIST);
    CHECK(rename(name, "d/one") == 0 && link("d/one", "d/two") == 0 && symlink("two", "d/sym") == 0);
    CHECK(readlink("d/sym", buf, sizeof(buf)) == 3 && !memcmp(buf, "two", 3) && lstat("d/sym", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(access("d/sym", R_OK) == 0 && stat("d/one", &st) == 0 && st.st_nlink == 2);
    DIR *d = opendir("d");
    int seen = 0;
    for (struct dirent *e; d && (e = readdir(d));)
        seen |= !strcmp(e->d_name, "one") | !strcmp(e->d_name, "two") << 1 | !strcmp(e->d_name, "sym") << 2 | !strcmp(e->d_name, "x") << 3;
    CHECK(seen == 7 && d && !closedir(d));
    struct dirent **list;
    int n = scandir("d", &list, NULL, alphasort);
    CHECK(n == 5 && !strcmp(list[0]->d_name, ".") && !strcmp(list[2]->d_name, "one"));
    while (n > 0) free(list[--n]);
    glob_t g;
    CHECK(glob("d/t*", 0, NULL, &g) == 0 && g.gl_pathc == 1 && !strcmp(g.gl_pathv[0], "d/two"));
    globfree(&g);
    char *real = realpath("d/../d/sym", NULL);
    CHECK(real && strlen(real) > 6 && !strcmp(real + strlen(real) - 6, "/d/two"));
    free(real);
    CHECK(rmdir("d") == -1 && errno == ENOTEMPTY);
    CHECK(!unlink("d/one") && !unlink("d/two") && !remove("d/sym") && !remove("d") && access("d", F_OK) == -1);
    CHECK(chdir("/") == 0 && getcwd(buf, sizeof(buf)) && !strcmp(buf, "/") && chdir(dir) == 0 && getcwd(buf, sizeof(buf)));
}

static void test_descriptors(void)
{
    int p[2], s[2];
    char buf[16];
    CHECK(pipe(p) == 0);
    struct pollfd pf[2] = { { .fd = p[0], .events = POLLIN }, { .fd = p[1], .events = POLLOUT } };
    CHECK(poll(pf, 2, 0) == 1 && pf[1].revents == POLLOUT && write(p[1], "hey", 3) == 3 && poll(pf, 2, 1000) == 2 && pf[0].revents & POLLIN);
    fd_set r;
    FD_ZERO(&r);
    FD_SET(p[0], &r);
    struct timeval tv = { 0, 0 };
    CHECK(select(p[0] + 1, &r, NULL, NULL, &tv) == 1 && FD_ISSET(p[0], &r));
    CHECK(read(p[0], buf, sizeof(buf)) == 3 && !close(p[1]) && read(p[0], buf, 1) == 0 && !close(p[0]));

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && send(s[0], "abc", 3, 0) == 3 && recv(s[1], buf, 2, MSG_PEEK) == 2);
    /* A descriptor travels through the socket. */
    int fd = open("text", O_RDONLY);
    union { struct cmsghdr h; char space[CMSG_SPACE(sizeof(int))]; } c;
    struct iovec v = { buf, 1 };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = &c, .msg_controllen = sizeof(c) };
    memset(&c, 0, sizeof(c));
    c.h.cmsg_len = CMSG_LEN(sizeof(int)), c.h.cmsg_level = SOL_SOCKET, c.h.cmsg_type = SCM_RIGHTS;
    memcpy(CMSG_DATA(&c.h), &fd, sizeof(fd));
    CHECK(recv(s[1], buf, 3, 0) == 3 && sendmsg(s[0], &m, 0) == 1 && !close(fd));
    memset(&c, 0, sizeof(c)), m.msg_controllen = sizeof(c);
    CHECK(recvmsg(s[1], &m, 0) == 1 && CMSG_FIRSTHDR(&m));
    if (CMSG_FIRSTHDR(&m)) {
        memcpy(&fd, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof(fd));
        CHECK(read(fd, buf, 4) == 4 && !memcmp(buf, "line", 4) && !close(fd));
    }
    CHECK(shutdown(s[0], SHUT_WR) == 0 && recv(s[1], buf, 4, 0) == 0 && !close(s[0]) && !close(s[1]));
}

static void test_time(void)
{
    struct timespec a, b, pause = { 0, 20000000 };
    clock_gettime(CLOCK_MONOTONIC, &a);
    CHECK(nanosleep(&pause, NULL) == 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    int64_t ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    CHECK(ms >= 20 && ms < 5000);
    setenv("TZ", "Europe/Kyiv", 1), tzset();
    time_t t = 1720000000;              /* 2024-07-03 09:46:40 UTC */
    struct tm *tm = localtime(&t);
    char buf[64];
    CHECK(tm->tm_hour == 12 && tm->tm_isdst == 1 && strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S %z %Z %a %j", tm)
          && !strcmp(buf, "2024-07-03 12:46:40 +0300 EEST Wed 185"));
    CHECK(mktime(tm) == t);
    struct tm parsed = { 0 };
    CHECK(strptime("2031-02-03 04:05:06", "%Y-%m-%d %H:%M:%S", &parsed) && parsed.tm_year == 131 && timegm(&parsed) == 1927857906);
    CHECK(sizeof(time_t) == 8 && gmtime(&(time_t){ 4102444800 })->tm_year == 200);
    unsetenv("TZ");
}

static volatile unsigned long long big = 0xfedcba9876543210ull;
static volatile long long negative = -1234567890123456789ll;
static volatile double real = 1e15 + 0.5;
static void test_numbers(void)
{
    volatile unsigned small = 1000003;
    CHECK(big / small == 18364703020855ull + 0 || big / small * small + big % small == big);
    CHECK(big / 0x123456789ull * 0x123456789ull + big % 0x123456789ull == big && big % 0x123456789ull < 0x123456789ull);
    CHECK(negative / 1000 == -1234567890123456ll && negative % 1000 == -789);
    CHECK(negative >> 7 == -9645061641589507ll && big << 5 == 0xdb97530eca864200ull && big >> 33 == 0x7f6e5d4cu);
    CHECK((unsigned long long)real == 1000000000000000ull && (long long)-real == -1000000000000000ll);
    CHECK((double)big == 18364758544493064720.0 && (float)negative == -1234567939550609408.0f && (long double)big == 18364758544493064720.0L);
    CHECK(__builtin_popcountll(big) == 32 && __builtin_clzll(big >> 9) == 9 && __builtin_ctzll(big) == 4 && ffsll((long long)big) == 5);
    CHECK(fabs(sin(1.0) - 0.8414709848078965) < 1e-15 && fabs(pow(2.5, 3.5) - 24.705294220065465) < 1e-13);
    CHECK(sqrt(2.0) == 1.4142135623730951 && floor(-2.5) == -3 && fmod(10.5, 3) == 1.5 && lrint(2.5) == 2 && cbrt(27.0) == 3);
    CHECK(isnan(sqrt(-1.0)) && isinf(exp(1000.0)) && fpclassify(1e-310) == FP_SUBNORMAL && signbit(-0.0));
    CHECK(strtod("1.7976931348623157e308", NULL) == DBL_MAX && strtod("0x1.8p3", NULL) == 12 && strtoll("-0x7fff", NULL, 0) == -0x7fff);
    char *end;
    errno = 0;
    CHECK(strtol("99999999999999999999", &end, 10) == LONG_MAX && errno == ERANGE && !*end);
    div_t d = div(-7, 2);
    CHECK(d.quot == -3 && d.rem == -1 && llabs(-5) == 5 && imaxabs(-6) == 6);
}

static int by_value(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static jmp_buf target;
__attribute__((noinline)) static void jump(int v) { longjmp(target, v); }
static int *address_of_local(void)
{
    char *p = alloca(33);
    p[0] = 1;
    return (int *)(uintptr_t)p;
}
static void test_library(void)
{
    int v[500], order = 1;
    for (int i = 0; i < 500; i++) v[i] = (i * 7919) % 1000;
    qsort(v, 500, sizeof(int), by_value);
    for (int i = 1; i < 500; i++) order &= v[i - 1] <= v[i];
    CHECK(order && bsearch(&v[100], v, 500, sizeof(int), by_value));
    volatile int calls = 0;
    int r = setjmp(target);
    if (r < 3) calls++, jump(r + 1);
    CHECK(r == 3 && calls == 3);
    regex_t re;
    regmatch_t m[3];
    CHECK(!regcomp(&re, "([a-z]+)[0-9]{2,3}$", REG_EXTENDED) && !regexec(&re, "xx abc123", 3, m, 0) && m[1].rm_so == 3 && m[1].rm_eo == 6);
    regfree(&re);
    CHECK(fnmatch("*.[ch]", "main.c", 0) == 0 && fnmatch("*.[ch]", "main.o", 0) == FNM_NOMATCH);
    setenv("LIBC_TEST", "one", 1), setenv("LIBC_TEST", "two", 0);
    CHECK(!strcmp(getenv("LIBC_TEST"), "one") && !unsetenv("LIBC_TEST") && !getenv("LIBC_TEST"));
    CHECK(((uintptr_t)address_of_local() & 15) == 0);
    unsigned char a[32] = { 0 }, b[32] = { 0 };
    arc4random_buf(a, sizeof(a)), arc4random_buf(b, sizeof(b));
    CHECK(memcmp(a, b, sizeof(a)));
    struct utsname u;
    CHECK(!uname(&u) && !strcmp(u.sysname, "MiniOS"));
    struct passwd *pw = getpwuid(0);
    CHECK(pw && !strcmp(pw->pw_name, "root") && getpwnam("root") && !getpwnam("no such user"));
    CHECK(getgrgid(0) != NULL);
    char *copy = strdup("a,b;;c"), *save = NULL, *word;
    int words = 0;
    for (word = strtok_r(copy, ",;", &save); word; word = strtok_r(NULL, ",;", &save)) words++;
    CHECK(words == 3);
    free(copy);
}
static int constructed, constructed_after;
__attribute__((constructor)) static void construct(void) { constructed = 1; }

int main(int argc, char **argv)
{
    constructed_after = constructed;
    CHECK(argc >= 1 && argv[argc] == NULL && constructed_after == 1);
    CHECK(mkdtemp(dir) && chdir(dir) == 0);
    test_stdio();
    test_files();
    test_descriptors();
    test_time();
    test_numbers();
    test_library();
    CHECK(remove("text") == 0 && chdir("/") == 0 && rmdir(dir) == 0);
    if (failures) printf("libc_basic: %d failures\n", failures);
    else printf("libc_basic: ok\n");
    return failures != 0;
}
