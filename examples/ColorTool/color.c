// A tiny CSS color converter for the MiniOS Linux development terminal.
#include <stdio.h>
#include <string.h>

static int value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int convert(const char *text)
{
    if (*text == '#') ++text;
    size_t size = strlen(text);
    if (size != 3 && size != 6) return 0;
    int rgb[3];
    for (int i = 0; i < 3; ++i) {
        int high = value(*text++);
        int low = size == 3 ? high : value(*text++);
        if (high < 0 || low < 0) return 0;
        rgb[i] = high * 16 + low;
    }
    printf("rgb(%d, %d, %d)\n", rgb[0], rgb[1], rgb[2]);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc == 2 && convert(argv[1])) return 0;
    fputs("Usage: ./color RRGGBB or ./color RGB\n", stderr);
    return 2;
}
