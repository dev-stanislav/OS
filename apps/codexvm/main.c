#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    const char *mode = argc == 2 && !strcmp(argv[1], "--projects") ? "--codex-projects" : "--codex";
    execl("/Applications/terminal.miniapp/terminal", "terminal", mode, (char *)0);
    perror("codexvm");
    return 1;
}
