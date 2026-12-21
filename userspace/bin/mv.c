/* mv - move or rename files. */
#include <cmd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: mv [-ifnv] source target\n"
    "       mv [-ifnv] source... directory\n"
    "Move or rename files and directories.\n\n"
    "  -i  ask before replacing a file       -n  never replace a file\n"
    "  -f  do not ask                        -v  print what is moved\n";

static bool move(const char *from, const char *to, bool ask, bool force, bool keep, bool verbose)
{
    struct stat a, b;
    if (lstat(from, &a)) return cmd_err("%s", from), false;
    if (!lstat(to, &b)) {
        if (a.st_dev == b.st_dev && a.st_ino == b.st_ino && !strcmp(cmd_basename(from), cmd_basename(to)))
            return cmd_errx("'%s' and '%s' are the same file", from, to), false;
        if (keep) return true;
        if (!S_ISDIR(b.st_mode) &&
            (ask || (!force && !S_ISLNK(b.st_mode) && access(to, W_OK) && isatty(0))) &&
            !cmd_confirm("replace '%s'", to)) return true;
    }
    if (rename(from, to)) {
        if (errno != EXDEV) return cmd_err("cannot move '%s' to '%s'", from, to), false;
        /* Another filesystem: copy, and remove the source only if complete. */
        struct cmd_copy o = {.recursive = true, .preserve = true, .force = true};
        if (!lstat(to, &b) && S_ISDIR(b.st_mode) && rmdir(to)) return cmd_err("%s", to), false;
        if (!cmd_copy(from, to, &o)) return cmd_errx("'%s' was not removed", from), false;
        if (!cmd_remove_tree(from)) return false;
    }
    if (verbose) printf("'%s' -> '%s'\n", from, to);
    return true;
}

int main(int argc, char **argv)
{
    bool ask = false, force = false, keep = false, verbose = false;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "ifnv", "interactive:i force:f no-clobber:n verbose:v")) != -1) {
        if (c == 'i') ask = true, force = keep = false;
        if (c == 'f') force = true, ask = keep = false;
        if (c == 'n') keep = true, ask = force = false;
        if (c == 'v') verbose = true;
    }
    char **v = argv + cmd_optind;
    int n = argc - cmd_optind;
    if (n < 2) cmd_usage(n ? "missing target after '%s'" : "missing file names", n ? v[0] : "");
    char *target = v[n - 1];
    bool dir = cmd_is_dir(target);
    if (n > 2 && !dir) cmd_diex(1, "'%s' is not a directory", target);
    for (int i = 0; i < n - 1; i++) {
        size_t len = strlen(v[i]);
        while (len > 1 && v[i][len - 1] == '/') v[i][--len] = 0;
        char *to = dir ? cmd_join(target, cmd_basename(v[i])) : cmd_strdup(target);
        if (!move(v[i], to, ask, force, keep, verbose)) cmd_status = 1;
        free(to);
    }
    return cmd_finish();
}
