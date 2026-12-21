/* Local time.
 *
 * A zone is a list of eras, each with a POSIX rule ("EET-2EEST,M3.5.0/3,
 * M10.5.0/4") that holds from its start on.  Named zones come from the built-in
 * table (zones.h, made by mkzones.py from the tz database, correct from 1970);
 * before the first era its rule is used.  A TZ rule given by the user is a zone
 * with a single era. */
#include "time_impl.h"
#include <ctype.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "zones.h"

#define PREFERENCE "/Library/Preferences/timezone"
#define NAME_SIZE 16

struct change {                         /* when summer time starts or ends */
    char kind;                          /* 'M', 'J' or 'D' (0..365) */
    short month, week, day;
    int time;
};
struct rule {
    char name[2][NAME_SIZE];
    int offset[2];                      /* seconds east of UTC */
    signed char has_dst, permanent;     /* permanent: always summer time */
    struct change change[2];
};

static lock_t tz_lock;
static struct {
    int ready;
    char setting[128];                  /* the TZ value in use */
    int from_file;
    struct timespec file_time;
    unsigned first, count;              /* eras; count 0: `user` alone */
    struct rule user;
} zone;

/* --- POSIX rules --------------------------------------------------------- */
static const char *parse_name(const char *s, char *out)
{
    size_t n = 0;
    int quoted = *s == '<';
    s += quoted;
    while (quoted ? isalnum((unsigned char)*s) || *s == '+' || *s == '-'
                  : isalpha((unsigned char)*s)) {
        if (n < NAME_SIZE - 1) out[n++] = *s;
        s++;
    }
    out[n] = 0;
    if (quoted && *s++ != '>') return NULL;
    return n >= 3 ? s : NULL;
}
static const char *parse_number(const char *s, int max, int *out)
{
    int v = 0;
    if (!isdigit((unsigned char)*s)) return NULL;
    while (isdigit((unsigned char)*s))
        if ((v = v * 10 + *s++ - '0') > max) return NULL;
    *out = v;
    return s;
}
static const char *parse_time(const char *s, int *out)
{
    int sign = *s == '-' ? -1 : 1, h, m = 0, sec = 0;
    if (*s == '-' || *s == '+') s++;
    if (!(s = parse_number(s, 167, &h))) return NULL;
    if (*s == ':' && !(s = parse_number(s + 1, 59, &m))) return NULL;
    if (*s == ':' && !(s = parse_number(s + 1, 59, &sec))) return NULL;
    *out = sign * (h * 3600 + m * 60 + sec);
    return s;
}
static const char *parse_change(const char *s, struct change *c)
{
    int a, b, d;
    c->time = 7200;
    c->kind = *s == 'M' || *s == 'J' ? *s++ : 'D';
    if (c->kind == 'M') {
        if (!(s = parse_number(s, 12, &a)) || *s++ != '.' || !(s = parse_number(s, 5, &b))
            || *s++ != '.' || !(s = parse_number(s, 6, &d)) || !a || !b) return NULL;
        c->month = (short)a, c->week = (short)b;
    } else {
        if (!(s = parse_number(s, 365, &d)) || (c->kind == 'J' && !d)) return NULL;
    }
    c->day = (short)d;
    return *s == '/' ? parse_time(s + 1, &c->time) : s;
}
static int parse_rule(const char *s, struct rule *r)
{
    int v;
    memset(r, 0, sizeof(*r));
    if (*s == '!') {                    /* only in zones.h */
        r->permanent = 1;
        s++;
    }
    if (!(s = parse_name(s, r->name[0])) || !(s = parse_time(s, &v))) return -1;
    r->offset[0] = r->offset[1] = -v;
    if (!*s) {
        strcpy(r->name[1], r->name[0]);
        return 0;
    }
    if (!(s = parse_name(s, r->name[1]))) return -1;
    r->has_dst = 1;
    r->offset[1] = r->offset[0] + 3600;
    if (*s && *s != ',') {
        if (!(s = parse_time(s, &v))) return -1;
        r->offset[1] = -v;
    }
    if (!*s) s = ",M3.2.0,M11.1.0";     /* POSIX leaves it open; the usual default */
    if (*s != ',' || !(s = parse_change(s + 1, &r->change[0]))) return -1;
    if (*s != ',' || !(s = parse_change(s + 1, &r->change[1]))) return -1;
    return *s ? -1 : 0;
}

/* Local time of a change, in seconds since 1970 as if it were UTC. */
static int64_t change_time(const struct change *c, int64_t year)
{
    int64_t day;
    if (c->kind == 'M') {
        int64_t first = __days_from_civil(year, (unsigned)c->month, 1);
        int wday = (int)((first % 7 + 7 + 4) % 7);
        day = first + (c->day - wday + 7) % 7 + (c->week - 1) * 7;
        int64_t next = c->month == 12 ? __days_from_civil(year + 1, 1, 1)
                                      : __days_from_civil(year, (unsigned)c->month + 1, 1);
        if (day >= next) day -= 7;
    } else {
        day = __days_from_civil(year, 1, 1) + c->day;
        if (c->kind == 'J') day -= !(is_leap(year) && c->day >= 60);
    }
    return day * 86400 + c->time;
}

static int rule_is_dst(const struct rule *r, int64_t t)
{
    struct tm tm;
    if (!r->has_dst || __seconds_to_tm(t + r->offset[0], &tm)) return r->permanent;
    /* The latest change at or before t decides.  Changes of the neighbouring
     * years count: "/-2" or "/26" move them across New Year. */
    int64_t year = (int64_t)tm.tm_year + 1900, best = INT64_MIN;
    int dst = 0;
    for (int64_t y = year - 1; y <= year + 1; y++)
        for (int i = 0; i < 2; i++) {
            int64_t when = change_time(&r->change[i], y) - r->offset[i];
            /* At equal times the end comes first: summer time all year. */
            if (when <= t && (when > best || (when == best && !i))) best = when, dst = !i;
        }
    return dst;
}

/* --- Zones --------------------------------------------------------------- */
static int find_zone(const char *name)
{
    for (int alias = 0; alias < 2; alias++) {
        for (size_t lo = 0, hi = countof(zone_table); lo < hi;) {
            size_t mid = (lo + hi) / 2;
            int order = strcmp(name, zone_table[mid].name);
            if (!order) return (int)mid;
            if (order < 0) hi = mid;
            else lo = mid + 1;
        }
        for (size_t i = 0; i < countof(zone_aliases); i++)
            if (!strcmp(name, zone_aliases[i][0])) name = zone_aliases[i][1];
    }
    return -1;
}
const char *minios_timezone_name(size_t index)
{
    return index < countof(zone_table) ? zone_table[index].name : NULL;
}

/* The rule in force at time t.  Parsing takes a fraction of a microsecond, but
 * the last one is kept as most programs stay in one era. */
static const struct rule *rule_at(int64_t t)
{
    static struct rule parsed;
    static int parsed_era = -1;
    if (!zone.count) return &zone.user;
    unsigned i = zone.count - 1;
    while (i && t < (int64_t)zone_eras[zone.first + i].start) i--;
    if (parsed_era != (int)(zone.first + i)) {
        parsed_era = (int)(zone.first + i);
        parse_rule(zone_rules + zone_eras[parsed_era].rule, &parsed);
    }
    return &parsed;
}

/* Names in struct tm must stay valid after later calls, so each one is kept
 * once.  The number of different names is small; a full table (only possible
 * with a program that sets hundreds of made-up zones) falls back to "???". */
static const char *intern(const char *name)
{
    static char names[1024];
    size_t pos = 0;
    while (names[pos]) {
        if (!strcmp(names + pos, name)) return names + pos;
        pos += strlen(names + pos) + 1;
    }
    size_t n = strlen(name) + 1;
    if (pos + n >= sizeof(names)) return "???";
    return memcpy(names + pos, name, n);
}

char *tzname[2] = { (char *)"UTC", (char *)"UTC" };
long timezone;
int daylight;

static void use_setting(const char *value)
{
    static const struct rule utc = { { "UTC", "UTC" }, { 0, 0 }, 0, 0, { { 0 }, { 0 } } };
    strlcpy(zone.setting, value, sizeof(zone.setting));
    if (*value == ':') value++;
    int i = find_zone(value);
    zone.count = 0;
    if (i >= 0) zone.first = zone_table[i].first, zone.count = zone_table[i].count;
    else if (*value == '!' || parse_rule(value, &zone.user)) zone.user = utc;
    zone.ready = 1;

    const struct rule *r = rule_at(INT64_MAX);
    tzname[0] = (char *)intern(r->name[0]);
    tzname[1] = (char *)intern(r->name[1]);
    timezone = -r->offset[0];
    daylight = r->has_dst;
}

/* `refresh`: also notice a changed preference file (one system call). */
static void update(int refresh)
{
    const char *env = getenv("TZ");
    if (env) {
        if (!zone.ready || zone.from_file || strncmp(env, zone.setting, sizeof(zone.setting) - 1)) {
            zone.from_file = 0;
            use_setting(env);
        }
        return;
    }
    if (zone.ready && zone.from_file && !refresh) return;
    struct stat st;
    if (stat(PREFERENCE, &st)) memset(&st, 0, sizeof(st));
    if (zone.ready && zone.from_file && st.st_mtim.tv_sec == zone.file_time.tv_sec
        && st.st_mtim.tv_nsec == zone.file_time.tv_nsec) return;
    zone.from_file = 1;
    zone.file_time = st.st_mtim;
    size_t len = 0;
    char *text = st.st_mode ? __read_small_file(PREFERENCE, 256, &len) : NULL;
    if (text) text[strcspn(text, " \t\r\n")] = 0;
    use_setting(text ? text : "UTC");
    free(text);
}

void tzset(void)
{
    lock(&tz_lock);
    update(1);
    unlock(&tz_lock);
}

static struct tm *to_local(int64_t t, struct tm *tm, int refresh)
{
    struct tm new;
    lock(&tz_lock);
    update(refresh);
    const struct rule *r = rule_at(t);
    int dst = rule_is_dst(r, t);
    long offset = r->offset[dst];
    const char *name = intern(r->name[dst]);
    unlock(&tz_lock);
    if (__seconds_to_tm(t + offset, &new)) return NULL;
    new.tm_isdst = dst;
    new.tm_gmtoff = offset;
    new.tm_zone = name;
    *tm = new;
    return tm;
}
struct tm *localtime_r(const time_t *restrict t, struct tm *restrict tm)
{
    return to_local(*t, tm, 0);
}
struct tm *localtime(const time_t *t)
{
    static struct tm tm;
    return to_local(*t, &tm, 1);
}

static int offset_at(int64_t t, int *dst)
{
    const struct rule *r = rule_at(t);
    *dst = rule_is_dst(r, t);
    return r->offset[*dst];
}

time_t mktime(struct tm *tm)
{
    int64_t local = __tm_to_seconds(tm), result;
    int want = tm->tm_isdst < 0 ? -1 : tm->tm_isdst > 0, dst[2], check;
    lock(&tz_lock);
    update(1);
    /* A change of the offset within a day of the wanted time gives two
     * candidates.  Both may be right (the hour that repeats: take the first
     * one, or the one tm_isdst asks for) or none (the hour that is skipped:
     * then continue with the old offset, which moves the time forward). */
    int64_t offset[2] = { offset_at(local - 86400 - offset_at(local, &check), &dst[0]),
                          offset_at(local + 86400 - offset_at(local, &check), &dst[1]) };
    int valid[2];
    for (int i = 0; i < 2; i++) valid[i] = offset_at(local - offset[i], &dst[i]) == offset[i];
    int pick = valid[0] || !valid[1] ? 0 : 1;
    if (valid[0] && valid[1] && want >= 0 && dst[0] != want && dst[1] == want) pick = 1;
    result = local - offset[pick];
    if (want >= 0 && dst[pick] != want && (valid[0] || valid[1])) {
        /* E.g. a winter time with tm_isdst = 1: the clock shows one hour more
         * than standard time would. */
        const struct rule *r = rule_at(result);
        if (r->has_dst) result = local - r->offset[want];
    }
    unlock(&tz_lock);
    return to_local(result, tm, 0) ? result : -1;
}
time_t timelocal(struct tm *tm) { return mktime(tm); }
