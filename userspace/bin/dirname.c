/* dirname - a path without its last part. */
#include <cmd.h>
#include <string.h>

static const char help[] =
    "Usage: dirname path...\n"
    "Print each path without its last component.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    cmd_getopt(argc, argv, "+", "");
    if (cmd_optind >= argc) cmd_usage("missing path");
    for (int i = cmd_optind; i < argc; i++) {
        const char *s = argv[i];
        size_t n = strlen(s);
        while (n > 1 && s[n - 1] == '/') n--;
        while (n > 0 && s[n - 1] != '/') n--;
        while (n > 1 && s[n - 1] == '/') n--;
        if (n) printf("%.*s\n", (int)n, s);
        else puts(".");
    }
    return cmd_finish();
}
