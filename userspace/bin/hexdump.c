/* hexdump - show the bytes of files. */
#include <cmd.h>
#include <string.h>

static const char help[] =
    "Usage: hexdump [-C] [-n N] [-s N] [file...]\n"
    "Show bytes as hexadecimal numbers and as text.\n\n"
    "  -n N  only N bytes   -s N  skip N bytes first   -v  print repeated lines\n"
    "  -C    accepted for compatibility: this is the only format\n";

int main(int argc, char **argv)
{
    int c;
    long long limit = -1, skip = 0;
    bool all = false, repeating = false;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "Cvn:s:", "canonical:C no-squeezing:v length:n skip:s")) != -1) {
        if (c == 'v') all = true;
        if (c == 'n' && (!cmd_size(cmd_optarg, &limit) || limit < 0)) cmd_usage("-n needs a number");
        if (c == 's' && (!cmd_size(cmd_optarg, &skip) || skip < 0)) cmd_usage("-s needs a number");
    }
    char *stdin_only[] = {"-", NULL}, **files = cmd_optind < argc ? argv + cmd_optind : stdin_only;
    unsigned char line[16], before[16];
    unsigned long long at = skip;
    size_t n = 0;
    FILE *f = NULL;
    for (bool end = false; !end;) {
        /* The files are one stream: a line may continue in the next one. */
        c = limit == 0 ? EOF : f ? getc(f) : EOF;
        if (c == EOF) {
            if (f) cmd_close(f, files[-1]);
            f = NULL;
            if (limit != 0 && *files) {
                f = cmd_open(*files++);
                continue;
            }
            end = true;
        } else {
            if (skip) {
                skip--;
                continue;
            }
            if (limit > 0) limit--;
            line[n++] = (unsigned char)c;
            if (n < sizeof(line)) continue;
        }
        if (!n) break;
        if (!all && !end && n == 16 && at > (unsigned long long)16 && !memcmp(line, before, 16)) {
            if (!repeating) puts("*");
            repeating = true;
        } else {
            repeating = false;
            printf("%08llx ", at);
            for (size_t i = 0; i < 16; i++) {
                if (i == 8) putchar(' ');
                if (i < n) printf(" %02x", line[i]);
                else fputs("   ", stdout);
            }
            fputs("  |", stdout);
            for (size_t i = 0; i < n; i++) putchar(line[i] >= 32 && line[i] < 127 ? line[i] : '.');
            puts("|");
        }
        memcpy(before, line, sizeof(before));
        at += n;
        n = 0;
    }
    if (at) printf("%08llx\n", at);
    return cmd_finish();
}
