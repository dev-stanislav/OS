/* cp - copy files and directories. */
#include <cmd.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: cp [-rpaifvnP] source target\n"
    "       cp [-rpaifvnP] source... directory\n"
    "Copy files.\n\n"
    "  -r  copy directories with everything inside (also -R)\n"
    "  -p  keep owner, permissions and times\n"
    "  -a  like -r -p\n"
    "  -P  copy symbolic links as links\n"
    "  -i  ask before replacing a file\n"
    "  -n  never replace a file\n"
    "  -f  replace files that cannot be written\n"
    "  -v  print what is copied\n";

int main(int argc, char **argv)
{
    struct cmd_copy o = {0};
    bool keep = false;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "rRpaifvnP", "recursive:r archive:a interactive:i force:f verbose:v "
                           "no-clobber:n preserve:p no-dereference:P")) != -1) {
        if (c == 'r' || c == 'R' || c == 'a') o.recursive = true;
        if (c == 'p' || c == 'a') o.preserve = true;
        if (c == 'i') o.interactive = true, keep = false;
        if (c == 'n') keep = true, o.interactive = false;
        if (c == 'f') o.force = true;
        if (c == 'v') o.verbose = true;
        if (c == 'P') o.no_deref = true;
    }
    char **v = argv + cmd_optind;
    int n = argc - cmd_optind;
    if (n < 2) cmd_usage(n ? "missing target after '%s'" : "missing file names", n ? v[0] : "");
    char *target = v[n - 1];
    bool dir = cmd_is_dir(target);
    if (n > 2 && !dir) cmd_diex(1, "'%s' is not a directory", target);
    for (int i = 0; i < n - 1; i++) {
        char *source = v[i], *clean = cmd_strdup(source), *to = cmd_strdup(target);
        size_t len = strlen(clean);
        while (len > 1 && clean[len - 1] == '/') clean[--len] = 0;
        if (dir) {
            free(to);
            const char *base = cmd_basename(clean);
            /* "cp -r a/.. b" fills b itself instead of creating "b/..". */
            to = !strcmp(base, ".") || !strcmp(base, "..") || !*base ? cmd_strdup(target) : cmd_join(target, base);
        }
        struct stat st;
        if (!(keep && !lstat(to, &st)) && !cmd_copy(source, to, &o)) cmd_status = 1;
        free(clean);
        free(to);
    }
    return cmd_finish();
}
