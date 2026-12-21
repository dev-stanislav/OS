/* rmdir - remove empty directories. */
#include <cmd.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: rmdir [-p] directory...\n"
    "Remove empty directories.\n\n"
    "  -p  also remove the parents named in the path, if they become empty\n";

int main(int argc, char **argv)
{
    bool parents = false;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "p", "parents:p")) != -1) parents = true;
    if (cmd_optind >= argc) cmd_usage("missing directory name");
    for (int i = cmd_optind; i < argc; i++) {
        char *path = argv[i];
        for (;;) {
            if (rmdir(path)) {
                cmd_err("%s", path);
                break;
            }
            if (!parents) break;
            size_t n = strlen(path);
            while (n && path[n - 1] == '/') n--;
            while (n && path[n - 1] != '/') n--;
            while (n && path[n - 1] == '/') n--;
            if (!n) break;
            path[n] = 0;
        }
    }
    return cmd_finish();
}
