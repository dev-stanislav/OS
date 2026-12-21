/* cal - calendar. */
#include <cmd.h>
#include <string.h>
#include <time.h>

static const char help[] =
    "Usage: cal [-s] [-3] [[month] year]\n"
    "Show the calendar of this month, of a month or of a whole year.\n\n"
    "  -s  weeks start on Sunday (default: Monday)\n"
    "  -3  the months before and after as well\n";

static bool sunday, color;
static struct tm today;

static int days_in(int year, int month)
{
    static const char days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return days[month] + (month == 1 && leap);
}

/* 0 = Sunday (Sakamoto's method, Gregorian calendar). */
static int weekday(int year, int month, int day)
{
    static const char shift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    year -= month < 2;
    return (year + year / 4 - year / 100 + year / 400 + shift[month] + day) % 7;
}

static const char *month_name(int month)
{
    static char name[32];
    struct tm tm = {.tm_mon = month, .tm_mday = 1, .tm_year = 100};
    strftime(name, sizeof(name), "%B", &tm);
    return name;
}

/* Prints `count` months side by side. */
static void print(int year, int month, int count, bool with_year)
{
    for (int i = 0; i < count; i++) {
        int m = (month + i) % 12, y = year + (month + i) / 12;
        char title[48];
        if (with_year) snprintf(title, sizeof(title), "%s %d", month_name(m), y);
        else snprintf(title, sizeof(title), "%s", month_name(m));
        int n = (int)strlen(title), left = (20 - n) / 2;
        printf("%*s%s", left, "", title);
        if (i + 1 < count) printf("%*s", 22 - left - n, "");
    }
    putchar('\n');
    for (int i = 0; i < count; i++)
        printf("%s%s", sunday ? "Su Mo Tu We Th Fr Sa" : "Mo Tu We Th Fr Sa Su", i + 1 < count ? "  " : "\n");
    for (int week = 0; week < 6; week++) {
        for (int i = 0; i < count; i++) {
            int m = (month + i) % 12, y = year + (month + i) / 12;
            int first = weekday(y, m, 1);
            if (!sunday) first = (first + 6) % 7;
            for (int d = 0; d < 7; d++) {
                int day = week * 7 + d - first + 1;
                bool now = y == today.tm_year + 1900 && m == today.tm_mon && day == today.tm_mday;
                if (day < 1 || day > days_in(y, m)) fputs("  ", stdout);
                else printf(now && color ? "\033[7m%2d\033[0m" : "%2d", day);
                if (d < 6) putchar(' ');
            }
            if (i + 1 < count) fputs("  ", stdout);
        }
        putchar('\n');
    }
}

int main(int argc, char **argv)
{
    int c;
    bool three = false;
    long long month, year;
    time_t now = time(NULL);
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "sm3", "sunday:s monday:m three:3")) != -1) {
        if (c == '3') three = true;
        else sunday = c == 's';
    }
    today = *localtime(&now);
    color = cmd_want_color(stdout);
    month = today.tm_mon + 1;
    year = today.tm_year + 1900;
    int n = argc - cmd_optind;
    if (n > 2) cmd_usage("too many arguments");
    if (n && !cmd_number(argv[argc - 1], 1, 9999, &year)) cmd_usage("the year must be between 1 and 9999");
    if (n == 2 && !cmd_number(argv[cmd_optind], 1, 12, &month)) cmd_usage("the month must be between 1 and 12");
    if (n == 1) {
        printf("%*lld\n\n", 34, year);
        for (int m = 0; m < 12; m += 3) print((int)year, m, 3, false);
    } else if (three) {
        int first = (int)month - 2, y = (int)year;
        if (first < 0) first += 12, y--;
        print(y, first, 3, true);
    } else {
        print((int)year, (int)month - 1, 1, true);
    }
    return cmd_finish();
}
