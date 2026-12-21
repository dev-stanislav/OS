/* hostname - show or set the name of this computer. */
#include <cmd.h>
#include <ctype.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: hostname [NAME]\n"
    "Print the name of this computer, or change it (root only).  The new name is\n"
    "also written to /System/Config/hostname for the next start.\n";

int main(int argc, char **argv)
{
    char name[65] = "";
    cmd_init(argc, argv, help);
    cmd_getopt(argc, argv, "", "");
    if (argc - cmd_optind > 1) cmd_usage("too many arguments");
    if (cmd_optind == argc) {
        if (gethostname(name, sizeof(name) - 1)) cmd_die(1, "cannot read the name");
        puts(name);
        return cmd_finish();
    }
    const char *new = argv[cmd_optind];
    size_t n = strlen(new);
    if (!n || n > 63 || new[0] == '-' || new[n - 1] == '-') cmd_diex(1, "'%s' is not a possible name", new);
    for (const char *s = new; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '-' && *s != '.') cmd_diex(1, "only letters, digits, - and . are possible");
    if (sethostname(new, n)) cmd_die(1, "cannot set the name");
    char *path = cmd_join(cmd_config_dir, "hostname");
    FILE *f = fopen(path, "w");
    if (!f || fprintf(f, "%s\n", new) < 0 || fclose(f)) cmd_err("%s", path);
    return cmd_finish();
}
