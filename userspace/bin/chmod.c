/* chmod - change permissions. */
#include <cmd.h>
#include <string.h>

static const char help[] =
    "Usage: chmod [-Rvf] mode file...\n"
    "Change permissions.\n\n"
    "  mode  octal (644, 755) or symbolic: [ugoa][+-=][rwxXst], several with\n"
    "        commas.  u owner, g group, o others, a all; X means x for\n"
    "        directories and programs only\n"
    "  -R    directories with everything inside\n"
    "  -v    print every file that is changed\n"
    "  -f    no error messages\n";

static const char *mode_text;
static mode_t mask;
static bool recursive, verbose, quiet;

static int visit(const struct cmd_entry *e, void *context)
{
    mode_t mode;
    char text[11];
    (void)context;
    if (S_ISLNK(e->st.st_mode)) return CMD_WALK_NEXT;
    cmd_parse_mode(mode_text, e->st.st_mode, S_ISDIR(e->st.st_mode), mask, &mode);
    /* Directories are entered after the change, as `chmod -R u+rwx` needs. */
    if (chmod(e->path, mode)) {
        if (quiet) cmd_status = 1;
        else cmd_err("%s", e->path);
    } else if (verbose && mode != (e->st.st_mode & 07777)) {
        printf("%04o %s %s\n", (unsigned)mode, cmd_mode_string(text, (e->st.st_mode & S_IFMT) | mode) + 1, e->path);
    }
    return recursive ? CMD_WALK_NEXT : CMD_WALK_PRUNE;
}

int main(int argc, char **argv)
{
    int c;
    mode_t ignored;
    cmd_init(argc, argv, help);
    /* "chmod -w file" is a mode, not an option. */
    for (int i = 1; i < argc && !mode_text; i++)
        if (argv[i][0] == '-' && argv[i][1] && strchr("rwxXst", argv[i][1]) &&
            cmd_parse_mode(argv[i], 0, false, 0, &ignored)) {
            mode_text = argv[i];
            memmove(argv + i, argv + i + 1, (argc - i) * sizeof(*argv));
            argc--;
        }
    while ((c = cmd_getopt(argc, argv, "Rvf", "recursive:R verbose:v silent:f quiet:f")) != -1) {
        if (c == 'R') recursive = true;
        if (c == 'v') verbose = true;
        if (c == 'f') quiet = true;
    }
    if (!mode_text && cmd_optind < argc) mode_text = argv[cmd_optind++];
    if (!mode_text || cmd_optind >= argc) cmd_usage("mode and file names expected");
    if (!cmd_parse_mode(mode_text, 0, false, 0, &ignored)) cmd_usage("'%s': bad mode", mode_text);
    mask = umask(0);
    umask(mask);
    for (int i = cmd_optind; i < argc; i++) cmd_walk(argv[i], CMD_WALK_FOLLOW_ROOT, visit, NULL);
    return cmd_finish();
}
