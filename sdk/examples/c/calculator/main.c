/* calculator [expression]: without an argument it reads expressions line by
 * line.  Build it with: cc -o calculator main.c parser.c functions.c */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "parser.h"

static int run(const char *text, int show_text)
{
    double result;
    int position;
    const char *error = calculate(text, &result, &position);
    if (!error) {
        printf("%.12g\n", result);
        return 0;
    }
    if (show_text) printf("%s\n", text);
    printf("%*s^ %s\n", position, "", error);
    return 1;
}

int main(int argc, char **argv)
{
    char line[256];
    int status = 0, terminal = isatty(0);

    if (argc > 1) return run(argv[1], 1);
    for (;;) {
        if (terminal) printf("> "), fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        line[strcspn(line, "\n")] = 0;
        if (line[strspn(line, " \t")]) status = run(line, !terminal);
    }
    return status;
}
