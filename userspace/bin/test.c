/* test - check files, texts and numbers (built into the shell as well). */
#include <cmd.h>

int main(int argc, char **argv)
{
    cmd_init(1, argv, "");
    return cmd_test(argc, argv);
}
