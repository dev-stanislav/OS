/* umount - detach filesystems. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: umount DIRECTORY|DEVICE...\n"
    "Write everything to the disk and detach the filesystem.\n";

int main(int argc, char **argv)
{
    size_t n = 0;
    cmd_init(argc, argv, help);
    cmd_getopt(argc, argv, "", "");
    if (cmd_optind == argc) cmd_usage("missing directory");
    struct si_mount *m = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*m), 0, &n);
    if (!m) cmd_die(1, "no information about filesystems");
    for (int i = cmd_optind; i < argc; i++) {
        char *path = realpath(argv[i], NULL);
        const char *target = NULL;
        /* The last one wins: it lies on top. */
        for (size_t k = 0; k < n; k++)
            if ((path && !strcmp(m[k].target, path)) || !strcmp(m[k].source, argv[i])) target = m[k].target;
        if (!target) cmd_errx("%s is not mounted", argv[i]);
        else if (minios_umount(target, 0)) cmd_err("%s", target);
        free(path);
    }
    return cmd_finish();
}
