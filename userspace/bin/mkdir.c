/* mkdir - create directories. */
#include <cmd.h>

static const char help[] =
    "Usage: mkdir [-pv] [-m mode] directory...\n"
    "Create directories.\n\n"
    "  -p       create missing parents, no error if it exists\n"
    "  -m mode  permissions, for example 700 or u=rwx,go=\n"
    "  -v       print each new directory\n";

int main(int argc, char **argv)
{
    bool parents = false, verbose = false, have_mode = false;
    mode_t mode = 0777;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "pvm:", "parents:p verbose:v mode:m")) != -1) {
        if (c == 'p') parents = true;
        if (c == 'v') verbose = true;
        if (c == 'm') {
            if (!cmd_parse_mode(cmd_optarg, 0777, true, 0, &mode)) cmd_usage("'%s': bad mode", cmd_optarg);
            have_mode = true;
        }
    }
    if (cmd_optind >= argc) cmd_usage("missing directory name");
    for (int i = cmd_optind; i < argc; i++) {
        bool existed = cmd_is_dir(argv[i]);
        if (parents ? !cmd_mkdirs(argv[i], 0777) : mkdir(argv[i], 0777) != 0) {
            cmd_err("%s", argv[i]);
            continue;
        }
        if (have_mode && !existed && chmod(argv[i], mode)) cmd_err("%s", argv[i]);
        if (verbose && !existed) printf("created directory '%s'\n", argv[i]);
    }
    return cmd_finish();
}
