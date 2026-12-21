/* yes - print a line until stopped. */
#include <cmd.h>

static const char help[] =
    "Usage: yes [text...]\n"
    "Print \"y\" or the text again and again.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    do {
        if (argc < 2) puts("y");
        for (int i = 1; i < argc; i++) printf("%s%c", argv[i], i + 1 < argc ? ' ' : '\n');
    } while (!ferror(stdout));
    return cmd_finish();
}
