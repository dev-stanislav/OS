/* readlink - print the target of a symbolic link. */
#include <cmd.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: readlink [-fn] link...\n"
    "Print where symbolic links point.\n\n"
    "  -f  follow everything and print the final absolute path,\n"
    "      whose last part need not exist\n"
    "  -n  no newline at the end\n";

int main(int argc, char **argv)
{
    bool full = false, newline = true;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "fn", "canonicalize:f no-newline:n")) != -1) {
        if (c == 'f') full = true;
        if (c == 'n') newline = false;
    }
    if (cmd_optind >= argc) cmd_usage("missing link name");
    for (int i = cmd_optind; i < argc; i++) {
        char text[PATH_MAX + 1];
        ssize_t n = -1;
        if (full) {
            char *path = realpath(argv[i], NULL);
            if (!path && errno == ENOENT) {             /* the last part may be missing */
                char *copy = cmd_strdup(argv[i]);
                char *slash = strrchr(copy, '/');
                if (slash) *slash = 0;
                char *dir = realpath(!slash ? "." : slash == copy ? "/" : copy, NULL);
                if (dir && cmd_basename(argv[i])[0]) path = cmd_join(dir, cmd_basename(argv[i]));
                free(dir);
                free(copy);
            }
            if (path) printf("%s%s", path, newline ? "\n" : "");
            else cmd_err("%s", argv[i]);
            free(path);
            continue;
        }
        n = readlink(argv[i], text, sizeof(text) - 1);
        if (n < 0) cmd_status = 1;              /* silent, as scripts expect */
        else printf("%.*s%s", (int)n, text, newline ? "\n" : "");
    }
    return cmd_finish();
}
