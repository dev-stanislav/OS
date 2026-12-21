/* seq - print a sequence of numbers. */
#include <cmd.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: seq [-w | -f FORMAT] [-s TEXT] [first [step]] last\n"
    "Print the numbers from first (1) to last.\n\n"
    "  -s TEXT  separator instead of a line break\n"
    "  -w       same width with leading zeros\n"
    "  -f FORMAT  like printf, for example %03g\n";

/* A format may contain one conversion of a double and nothing else. */
static bool good_format(const char *f)
{
    int conversions = 0;
    for (; *f; f++) {
        if (*f != '%') continue;
        if (*++f == '%') continue;
        f += strspn(f, "-+ 0#");
        size_t width = strspn(f, "0123456789");
        f += width;
        size_t precision = *f == '.' ? strspn(++f, "0123456789") : 0;
        f += precision;
        if (!*f || !strchr("aefgEG", *f) || width > 3 || precision > 3) return false;
        conversions++;
    }
    return conversions == 1;
}

/* Returns the digits after the point. */
static int parse(const char *s, double *v)
{
    char *end;
    *v = strtod(s, &end);
    if (end == s || *end || !isfinite(*v)) cmd_usage("'%s' is not a number", s);
    const char *point = strchr(s, '.');
    return point ? (int)strlen(point + 1) : 0;
}

int main(int argc, char **argv)
{
    int c, digits = 0, width = 0;
    const char *separator = "\n", *format = NULL;
    double v[3] = {1, 1, 1};
    cmd_init(argc, argv, help);
    /* Negative numbers look like options. */
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && !isdigit((unsigned char)argv[i][1]) && argv[i][1] != '.'; i++) {
        c = argv[i][1];
        if (c == 'w' && !argv[i][2]) width = 1;
        else if (c == 's') {
            if (!argv[i][2] && i + 1 >= argc) cmd_usage("-s needs a text");
            separator = argv[i][2] ? argv[i] + 2 : argv[++i];
        } else if (c == 'f') {
            if (!argv[i][2] && i + 1 >= argc) cmd_usage("-f needs a format");
            format = argv[i][2] ? argv[i] + 2 : argv[++i];
            if (!good_format(format)) cmd_usage("'%s' is not a format for one number", format);
        } else if (!strcmp(argv[i], "--")) {
            i++;
            break;
        } else cmd_usage("unknown option %s", argv[i]);
    }
    int n = argc - i;
    if (n < 1 || n > 3) cmd_usage("one to three numbers are needed");
    if (n == 1) parse(argv[i], &v[2]);
    else {
        digits = parse(argv[i], &v[0]);
        if (n == 3) {
            int d = parse(argv[i + 1], &v[1]);
            if (d > digits) digits = d;
        }
        parse(argv[argc - 1], &v[2]);
    }
    if (!v[1]) cmd_usage("the step must not be 0");
    if (digits > 15) digits = 15;
    if (width) {
        int a = snprintf(NULL, 0, "%.*f", digits, v[0]), b = snprintf(NULL, 0, "%.*f", digits, v[2]);
        width = a > b ? a : b;
    }
    /* Counting avoids the rounding errors of repeated additions. */
    double count = floor((v[2] - v[0]) / v[1] + 1e-10);
    for (double k = 0; k <= count; k++) {
        if (k) fputs(separator, stdout);
        if (format) printf(format, v[0] + k * v[1]);
        else printf("%0*.*f", width, digits, v[0] + k * v[1]);
        if (ferror(stdout)) break;
    }
    if (count >= 0) putchar('\n');
    return cmd_finish();
}
