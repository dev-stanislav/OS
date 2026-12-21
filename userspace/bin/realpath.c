/* realpath - print the absolute path without links, "." and "..". */
#include <cmd.h>
#include <stdlib.h>

static const char help[] =
    "Usage: realpath file...\n"
    "Print the absolute path of files, with all symbolic links resolved.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    while (cmd_getopt(argc, argv, "", "") != -1) {}
    if (cmd_optind >= argc) cmd_usage("missing file name");
    for (int i = cmd_optind; i < argc; i++) {
        char *path = realpath(argv[i], NULL);
        if (path) puts(path);
        else cmd_err("%s", argv[i]);
        free(path);
    }
    return cmd_finish();
}
