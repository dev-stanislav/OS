/* ln - create links. */
#include <cmd.h>
#include <stdlib.h>
#include <unistd.h>

static const char help[] =
    "Usage: ln [-sfnv] target [name]\n"
    "       ln [-sfnv] target... directory\n"
    "Create links to files.\n\n"
    "  -s  symbolic link: refers to the target by its path\n"
    "  -f  replace an existing name\n"
    "  -n  replace a link to a directory instead of using that directory\n"
    "  -v  print each new link\n";

int main(int argc, char **argv)
{
    bool symbolic = false, force = false, no_follow = false, verbose = false;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "sfnv", "symbolic:s force:f no-dereference:n verbose:v")) != -1) {
        if (c == 's') symbolic = true;
        if (c == 'f') force = true;
        if (c == 'n') no_follow = true;
        if (c == 'v') verbose = true;
    }
    char **v = argv + cmd_optind;
    int n = argc - cmd_optind;
    if (n < 1) cmd_usage("missing file names");
    struct stat st, target;
    const char *last = n > 1 ? v[n - 1] : ".";
    bool dir = cmd_is_dir(last) && !(no_follow && !lstat(last, &st) && S_ISLNK(st.st_mode));
    if (n > 2 && !dir) cmd_diex(1, "'%s' is not a directory", last);
    int count = n > 1 ? n - 1 : 1;
    for (int i = 0; i < count; i++) {
        char *name = dir ? cmd_join(last, cmd_basename(v[i])) : cmd_strdup(last);
        if (force && !lstat(name, &st)) {
            if (!stat(v[i], &target) && target.st_ino == st.st_ino && target.st_dev == st.st_dev) {
                cmd_errx("'%s' and '%s' are the same file", v[i], name);
                free(name);
                continue;
            }
            if (S_ISDIR(st.st_mode)) cmd_errx("'%s' is a directory", name);
            else if (unlink(name)) cmd_err("%s", name);
        }
        if (symbolic ? symlink(v[i], name) : link(v[i], name)) cmd_err("cannot link '%s' to '%s'", name, v[i]);
        else if (verbose) printf("'%s' -> '%s'\n", name, v[i]);
        free(name);
    }
    return cmd_finish();
}
