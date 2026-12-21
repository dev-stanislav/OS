/* sha256sum - SHA-256 checksums. */
#include <cmd.h>

int main(int argc, char **argv)
{
    return cmd_sum_main(argc, argv, true,
        "Usage: sha256sum [file...]\n"
        "       sha256sum -c [list...]\n"
        "Print SHA-256 checksums, or check the files of a list made this way.\n");
}
