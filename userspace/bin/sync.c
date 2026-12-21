/* sync - write everything to the disks. */
#include <cmd.h>
#include <fcntl.h>
#include <unistd.h>

static const char help[] =
    "Usage: sync [file...]\n"
    "Write all changes that are still in memory (or only those of the files)\n"
    "to the disk.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    if (argc < 2) sync();
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY | O_CLOEXEC);
        if (fd < 0 || fsync(fd)) cmd_err("%s", argv[i]);
        if (fd >= 0) close(fd);
    }
    return cmd_finish();
}
