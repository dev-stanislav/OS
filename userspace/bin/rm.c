/* rm - remove files and directories. */
#include <cmd.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: rm [-rfidv] file...\n"
    "Remove files.  There is no way to get them back.\n\n"
    "  -r  remove directories with everything inside (also -R)\n"
    "  -f  never ask, ignore missing files\n"
    "  -i  ask before each removal\n"
    "  -d  also remove empty directories\n"
    "  -v  print what is removed\n\n"
    "The root directory, '.' and '..' are never removed.\n";

static bool recursive, empty, force, ask, verbose;

static int visit(const struct cmd_entry *e, void *context)
{
    bool dir = S_ISDIR(e->st.st_mode);
    bool protected = !force && !S_ISLNK(e->st.st_mode) && access(e->path, W_OK) && isatty(0);
    (void)context;
    if (dir && !e->post) {
        if (empty && !recursive) {
            if (ask && !cmd_confirm("remove '%s'", e->path)) return CMD_WALK_PRUNE;
            if (rmdir(e->path)) cmd_err("%s", e->path);
            else if (verbose) printf("removed '%s'\n", e->path);
            return CMD_WALK_PRUNE;
        }
        if (!recursive) {
            cmd_errx("'%s' is a directory (use -r)", e->path);
            return CMD_WALK_PRUNE;
        }
        if (ask && !cmd_confirm("descend into '%s'", e->path)) return CMD_WALK_PRUNE;
        return CMD_WALK_NEXT;
    }
    if ((ask || protected) && !cmd_confirm("remove %s'%s'", protected ? "write-protected " : "", e->path))
        return CMD_WALK_NEXT;
    if (dir ? rmdir(e->path) : unlink(e->path)) cmd_err("%s", e->path);
    else if (verbose) printf("removed '%s'\n", e->path);
    return CMD_WALK_NEXT;
}

int main(int argc, char **argv)
{
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "rRfivd", "recursive:r force:f interactive:i verbose:v dir:d")) != -1) {
        if (c == 'r' || c == 'R') recursive = true;
        if (c == 'd') empty = true;
        if (c == 'f') force = true, ask = false;
        if (c == 'i') ask = true, force = false;
        if (c == 'v') verbose = true;
    }
    if (cmd_optind >= argc && !force) cmd_usage("missing file names");
    struct stat root, st;
    bool have_root = !stat("/", &root);
    for (int i = cmd_optind; i < argc; i++) {
        size_t len = strlen(argv[i]);
        while (len > 1 && argv[i][len - 1] == '/') len--;
        size_t base = len;
        while (base && argv[i][base - 1] != '/') base--;
        size_t n = len - base;
        const char *name = argv[i] + base;
        if (lstat(argv[i], &st)) {
            if (!force || (errno != ENOENT && errno != ENOTDIR)) cmd_err("%s", argv[i]);
        } else if (have_root && S_ISDIR(st.st_mode) && st.st_dev == root.st_dev && st.st_ino == root.st_ino) {
            cmd_errx("refusing to remove the root directory '%s'", argv[i]);
        } else if ((n == 1 && *name == '.') || (n == 2 && !memcmp(name, "..", 2))) {
            cmd_errx("refusing to remove '%s'", argv[i]);
        } else {
            cmd_walk(argv[i], CMD_WALK_POST, visit, NULL);
        }
    }
    return cmd_finish();
}
