/* cmp - compare files byte by byte. */
#include <cmd.h>
#include <string.h>

static const char help[] =
    "Usage: cmp [-sl] file1 file2\n"
    "Compare two files byte by byte.\n\n"
    "  -s  print nothing   -l  print every difference\n\n"
    "Exit status: 0 equal, 1 different, 2 error.\n";

int main(int argc, char **argv)
{
    int c;
    bool silent = false, list = false, differs = false;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "sl", "silent:s quiet:s verbose:l")) != -1) {
        if (c == 's') silent = true;
        if (c == 'l') list = true;
    }
    if (argc - cmd_optind < 1 || argc - cmd_optind > 2) cmd_usage("two files are needed");
    const char *name[2] = {argv[cmd_optind], cmd_optind + 1 < argc ? argv[cmd_optind + 1] : "-"};
    FILE *f[2];
    for (int i = 0; i < 2; i++) if (!(f[i] = cmd_open(name[i]))) return 2;
    unsigned long long at = 1, line = 1;
    for (;; at++) {
        int a = getc(f[0]), b = getc(f[1]);
        if (a == b) {
            if (a == EOF) break;
            line += a == '\n';
            continue;
        }
        differs = true;
        if (a == EOF || b == EOF) {
            if (!silent) cmd_errx("%s ends after byte %llu, line %llu", name[a != EOF], at - 1, line);
            break;
        }
        if (silent) break;
        if (!list) {
            printf("%s %s differ: byte %llu, line %llu\n", name[0], name[1], at, line);
            break;
        }
        printf("%llu %3o %3o\n", at, a, b);
        line += a == '\n';
    }
    if (ferror(f[0]) || ferror(f[1])) return cmd_err("read"), 2;
    return cmd_finish() && !differs ? 2 : differs;
}
