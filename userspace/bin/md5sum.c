/* md5sum - MD5 checksums. */
#include <cmd.h>

int main(int argc, char **argv)
{
    return cmd_sum_main(argc, argv, false,
        "Usage: md5sum [file...]\n"
        "       md5sum -c [list...]\n"
        "Print MD5 checksums, or check the files of a list made this way.\n\n"
        "MD5 only detects accidental changes: use sha256sum against forgery.\n");
}
