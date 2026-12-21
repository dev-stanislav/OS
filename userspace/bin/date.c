/* date - show or set the time. */
#include <cmd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char help[] =
    "Usage: date [-u] [-d TIME | -r FILE] [+FORMAT]\n"
    "       date [-u] -s TIME\n"
    "Show the time, or set the clock (root only).\n\n"
    "  -u       universal time (UTC)   -d TIME  show this time instead of now\n"
    "  -r FILE  time of the last change of FILE\n"
    "  -I       2026-01-31             -R       Sat, 31 Jan 2026 12:00:00 +0100\n"
    "  -Iseconds  2026-01-31T12:00:00+0100\n"
    "  -s TIME  set the clock\n\n"
    "TIME is \"2026-01-31 12:00:30\", \"12:00\", \"@seconds\", \"yesterday\", \"+3 days\",\n"
    "\"2 hours ago\".  FORMAT: %Y %m %d %H %M %S %y %b %B %a %A %j %u %V %p %I %Z\n"
    "%z %F %T %D %R %s (seconds since 1970) %N (nanoseconds) %n %t %%.\n";

int main(int argc, char **argv)
{
    int c;
    struct timespec t;
    const char *format = "%a %b %e %H:%M:%S %Z %Y";
    bool set = false;
    cmd_init(argc, argv, help);
    clock_gettime(CLOCK_REALTIME, &t);
    while ((c = cmd_getopt(argc, argv, "ud:s:r:I?R", "utc:u universal:u date:d set:s reference:r iso-8601:I "
                           "rfc-email:R")) != -1) {
        struct stat st;
        switch (c) {
        case 'u': setenv("TZ", "UTC0", 1); tzset(); break;
        case 's': set = true; __attribute__((fallthrough));
        case 'd': if (!cmd_parse_date(cmd_optarg, &t)) cmd_diex(1, "'%s' is not a time", cmd_optarg); break;
        case 'r':
            if (stat(cmd_optarg, &st)) cmd_die(1, "%s", cmd_optarg);
            t = st.st_mtim;
            break;
        case 'I':
            format = "%Y-%m-%d";
            if (cmd_optarg && !strncmp(cmd_optarg, "seconds", strlen(cmd_optarg))) format = "%Y-%m-%dT%H:%M:%S%z";
            else if (cmd_optarg && strcmp(cmd_optarg, "date")) cmd_usage("-I is possible with date or seconds");
            break;
        case 'R': format = "%a, %d %b %Y %H:%M:%S %z"; break;
        }
    }
    if (cmd_optind < argc) {
        format = argv[cmd_optind++];
        if (*format++ != '+' || cmd_optind < argc) cmd_usage("a format starts with '+'");
    }
    if (set && clock_settime(CLOCK_REALTIME, &t)) cmd_die(1, "cannot set the clock");
    struct tm *tm = localtime(&t.tv_sec);
    if (!tm) cmd_diex(1, "time out of range");
    /* strftime() has no %N, and an empty result cannot be told from a buffer
     * that is too small: so one conversion at a time. */
    for (const char *f = format; *f; f++) {
        char one[4] = "%", text[128];
        if (*f != '%' || !f[1]) {
            putchar(*f);
            continue;
        }
        if (*++f == 'N') printf("%09ld", (long)t.tv_nsec);
        else if (*f == 's') printf("%lld", (long long)t.tv_sec);
        else if (*f == '%') putchar('%');
        else {
            bool modified = (*f == 'E' || *f == 'O') && f[1];
            bool bare = *f == '-' && f[1];              /* %-d: no leading zero */
            if (modified || bare) f++;
            one[1] = *f;
            size_t n = strftime(text, sizeof(text), one, tm);
            const char *s = text;
            if (bare) while (n > 1 && (*s == '0' || *s == ' ')) s++, n--;
            fwrite(s, 1, n, stdout);
        }
    }
    putchar('\n');
    return cmd_finish();
}
