#define _GNU_SOURCE
#include "test.h"
#include <time.h>
#include <unistd.h>

struct tm *ml_localtime_r(const time_t *, struct tm *);
struct tm *ml_gmtime_r(const time_t *, struct tm *);
time_t ml_mktime(struct tm *);
time_t ml_timegm(struct tm *);
size_t ml_strftime(char *, size_t, const char *, const struct tm *);
char *ml_strptime(const char *, const char *, struct tm *);
const char *ml_minios_timezone_name(size_t);
int ml_setenv(const char *, const char *, int);
void ml_tzset(void);

static int same(const struct tm *a, const struct tm *b)
{
    return a->tm_sec == b->tm_sec && a->tm_min == b->tm_min && a->tm_hour == b->tm_hour
           && a->tm_mday == b->tm_mday && a->tm_mon == b->tm_mon && a->tm_year == b->tm_year
           && a->tm_wday == b->tm_wday && a->tm_yday == b->tm_yday;
}
#define SHOW(t) (t)->tm_year + 1900, (t)->tm_mon + 1, (t)->tm_mday, (t)->tm_hour, (t)->tm_min, \
        (t)->tm_sec, (t)->tm_isdst, (t)->tm_gmtoff, (t)->tm_zone
#define TM "%d-%02d-%02d %02d:%02d:%02d dst %d %+ld %s"

TEST(time_gmtime)
{
    for (int i = 0; i < 200000 * scale; i++) {
        time_t t = (time_t)rnd() >> (i % 3 ? 8 + below(50) : 27);
        struct tm a, b, c;
        struct tm *pa = gmtime_r(&t, &a), *pb = ml_gmtime_r(&t, &b);
        CHECK(!pa == !pb, "%ld", (long)t);
        if (!pa || !pb) continue;
        CHECK(same(&a, &b), "%ld", (long)t);
        CHECK(ml_timegm(&b) == t);
        c = a;
        c.tm_mon += (int)below(100) - 50, c.tm_mday += (int)below(1000) - 500;
        c.tm_hour += (int)below(1000) - 500, c.tm_min -= (int)below(100000), c.tm_sec += (int)below(1 << 30);
        b = a = c;
        if (abs(c.tm_year) > 2000000000) continue;
        CHECK(timegm(&a) == ml_timegm(&b) && same(&a, &b));
    }
}

static void compare_zone(const char *name, int n)
{
    setenv("TZ", name, 1);
    ml_setenv("TZ", name, 1);
    tzset();
    ml_tzset();
    int shown = 0;
    for (int i = 0; i < n && shown < 4; i++) {
        /* 1970 .. 2090, half of them close to the hour */
        time_t t = (time_t)(rnd() % 3786912000u);
        if (i & 1) t = t / 1800 * 1800 - (i & 2 ? 1 : 0);
        struct tm a, b;
        localtime_r(&t, &a);
        ml_localtime_r(&t, &b);
        int ok = same(&a, &b) && a.tm_isdst == b.tm_isdst && a.tm_gmtoff == b.tm_gmtoff
                 && !strcmp(a.tm_zone, b.tm_zone);
        CHECK(ok, "%s %ld: " TM " but " TM, name, (long)t, SHOW(&a), SHOW(&b));
        shown += !ok;
        struct tm c = a;
        time_t back = ml_mktime(&c);
        CHECK(back == t, "%s mktime " TM ": %ld, not %ld", name, SHOW(&a), (long)back, (long)t);
    }
}
TEST(time_zones)
{
    const char *name;
    int count = 0;
    for (; (name = ml_minios_timezone_name((size_t)count)); count++) {
        char path[200];
        snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", name);
        if (access(path, R_OK)) continue;       /* no database here */
        compare_zone(name, 4000 * scale);
    }
    CHECK(count >= 150);
}
TEST(time_posix_rules)
{
    static const char *const rules[] = {
        "EET-2EEST,M3.5.0/3,M10.5.0/4", "XST5XDT,M3.2.0,M11.1.0", "UTC0", "<-03>3", "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0",
        "NZST-12NZDT,M9.5.0,M4.1.0/3", "AAA1BBB,J60/0,J300/5", "AAA1BBB,59,300/23:59:59",
        "IST-2IDT,M3.4.4/26,M10.5.0", "<-02>2<-01>,M3.5.0/-1,M10.5.0/0",
    };
    for (size_t i = 0; i < sizeof(rules) / sizeof(*rules); i++) compare_zone(rules[i], 20000 * scale);
    static const char *const bad[] = { "", "nonsense", "A1", "EET", "EET-2EEST,M13.1.0,M1.1.1", "!EET-2",
                                       "EET-2EEST,M3", "Europe/Nowhere", "<", "EET999" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        time_t t = 1700000000;
        struct tm a, b;
        ml_setenv("TZ", bad[i], 1);
        ml_localtime_r(&t, &a);
        gmtime_r(&t, &b);
        CHECK(same(&a, &b) && !strcmp(a.tm_zone, "UTC"), "%s", bad[i]);
    }
}
TEST(time_mktime)
{
    static const char *const zones[] = { "Europe/Kyiv", "America/New_York", "Australia/Lord_Howe" };
    for (int z = 0; z < 3; z++) {
        setenv("TZ", zones[z], 1);
        ml_setenv("TZ", zones[z], 1);
        tzset();
        for (int i = 0; i < 30000 * scale; i++) {
            struct tm a = { .tm_year = 80 + (int)below(100), .tm_mon = (int)below(12),
                            .tm_mday = 1 + (int)below(31), .tm_hour = (int)below(24),
                            .tm_min = (int)below(60), .tm_isdst = -1 }, b = a, c;
            time_t t = mktime(&a), u = ml_mktime(&b);
            if (t != u) {               /* the repeated hour: both answers are right */
                c = a;
                c.tm_isdst = -1;
                CHECK(same(&a, &b) && llabs(t - u) <= 3600, "%s " TM " or " TM, zones[z], SHOW(&a), SHOW(&b));
            }
        }
    }
    ml_setenv("TZ", "Europe/Kyiv", 1);
    struct tm t = { .tm_year = 124, .tm_mon = 6, .tm_mday = 1, .tm_hour = 12, .tm_isdst = 0 };
    ml_mktime(&t);
    CHECK(t.tm_hour == 13 && t.tm_isdst == 1);
    struct tm gap = { .tm_year = 124, .tm_mon = 2, .tm_mday = 31, .tm_hour = 3, .tm_min = 30, .tm_isdst = -1 };
    ml_mktime(&gap);
    CHECK(gap.tm_hour == 4 && gap.tm_min == 30);
}

TEST(time_strftime)
{
    static const char conv[] = "aAbBcCdDeFgGhHIjklmMpPrRsSTuUVwWxXyYZnt%z";
    setenv("TZ", "Europe/Kyiv", 1);
    ml_setenv("TZ", "Europe/Kyiv", 1);
    tzset();
    for (int i = 0; i < 200000 * scale; i++) {
        time_t t = (time_t)(rnd() % 8000000000u);
        struct tm tm;
        localtime_r(&t, &tm);
        char f[16], a[600], b[600];
        int n = 0;
        f[n++] = '%';
        if (below(3) == 0) f[n++] = "-_0^#"[below(5)];
        /* Widths of %n, %t, %% and %z, and with "-", are oddities of glibc. */
        unsigned c = below(sizeof(conv) - 1);
        if (c < sizeof(conv) - 5 && f[n - 1] != '-' && below(4) == 0) f[n++] = (char)('1' + below(9));
        if (c >= sizeof(conv) - 5) n = 1;
        f[n++] = conv[c];
        f[n++] = '|', f[n] = 0;
        size_t max = below(8) ? sizeof(a) : below(20) + 1;
        size_t x = strftime(a, max, f, &tm), y = ml_strftime(b, max, f, &tm);
        CHECK(x == y && (!x || !strcmp(a, b)), "%s: \"%s\" but \"%s\"", f, x ? a : "", y ? b : "");
    }
}
TEST(time_strptime)
{
    static const char *const formats[] = {
        "%Y-%m-%d %H:%M:%S", "%d %b %Y %I:%M %p", "%a, %d %b %Y %T", "%y%m%d", "%Y %j", "%D %R", "%F %r",
        "%A %B %e %Y", "%Y %U %w", "%Y %W %u", "%c", "%s", "%Y-%m-%dT%H:%M:%S%z", "%C%y %h %d", "%H%M%S",
    };
    for (int i = 0; i < 100000 * scale; i++) {
        time_t t = (time_t)(rnd() % 4000000000u);
        struct tm tm, a, b;
        localtime_r(&t, &tm);
        const char *f = formats[below(sizeof(formats) / sizeof(*formats))];
        char text[200];
        size_t n = strftime(text, sizeof(text), f, &tm);
        int plain = strstr(f, "%w") || strstr(f, "%u") || strstr(f, "%z");
        if (plain && strstr(text, " 00 ")) continue;    /* days of the year before */
        if (!plain && below(4) == 0) text[below((unsigned)n)] = "0 9a:x"[below(6)];
        memset(&a, 0, sizeof(a));
        memset(&b, 0, sizeof(b));
        if (strstr(text, " -") || strstr(text, "- ") || text[0] == '-') continue;   /* years < 0 */
        char *x = strptime(text, f, &a), *y = ml_strptime(text, f, &b);
        CHECK(x == y, "\"%s\" as %s: %td %td", text, f, x ? x - text : -1, y ? y - text : -1);
        if (x && y) CHECK(same(&a, &b), "\"%s\" as %s: " TM " but " TM, text, f, SHOW(&a), SHOW(&b));
    }
}
