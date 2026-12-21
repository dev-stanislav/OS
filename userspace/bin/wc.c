/* wc - count lines, words and bytes. */
#include <cmd.h>
#include <ctype.h>
#include <string.h>

static const char help[] =
    "Usage: wc [-lwcmL] [file...]\n"
    "Count lines, words and bytes (all three by default).\n\n"
    "  -l  lines   -w  words   -c  bytes   -m  characters   -L  longest line\n";

enum { LINES, WORDS, CHARS, BYTES, LONGEST, KINDS };
static bool show[KINDS];
static int width = 1;

static void print(const unsigned long long *n, const char *name)
{
    bool first = true;
    for (int i = 0; i < KINDS; i++) {
        if (!show[i]) continue;
        printf("%s%*llu", first ? "" : " ", width, n[i]);
        first = false;
    }
    if (name) printf(" %s", name);
    putchar('\n');
}

int main(int argc, char **argv)
{
    int c, kinds = 0;
    unsigned long long total[KINDS] = {0};
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "lwcmL", "lines:l words:w bytes:c chars:m max-line-length:L")) != -1)
        show[c == 'l' ? LINES : c == 'w' ? WORDS : c == 'm' ? CHARS : c == 'c' ? BYTES : LONGEST] = true;
    for (int i = 0; i < KINDS; i++) kinds += show[i];
    if (!kinds) show[LINES] = show[WORDS] = show[BYTES] = true, kinds = 3;
    int files = argc - cmd_optind;
    char *stdin_only[] = {"-", NULL}, **list = files ? argv + cmd_optind : stdin_only;
    /* Columns are as wide as the largest possible count. */
    if (kinds > 1 || files > 1) {
        unsigned long long size = 0;
        int least = 1;
        for (char **p = list; *p; p++) {
            struct stat st;
            if (strcmp(*p, "-") ? stat(*p, &st) : fstat(0, &st)) continue;
            if (S_ISREG(st.st_mode)) size += st.st_size;
            else least = 7;
        }
        for (; size >= 10; size /= 10) width++;
        if (width < least) width = least;
    }
    for (; *list; list++) {
        FILE *f = cmd_open(*list);
        if (!f) continue;
        unsigned long long n[KINDS] = {0}, column = 0;
        unsigned char buf[16384];
        bool in_word = false;
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), f)) > 0) {
            n[BYTES] += got;
            for (size_t i = 0; i < got; i++) {
                unsigned char ch = buf[i];
                bool begins = (ch & 0xc0) != 0x80;              /* not inside a UTF-8 character */
                if (begins) n[CHARS]++;
                if (ch == '\n') {
                    n[LINES]++;
                    column = 0;
                } else if (ch == '\t') column += 8 - column % 8;
                else if (ch >= 32 && ch != 127 && begins) column++;
                if (column > n[LONGEST]) n[LONGEST] = column;
                if (isspace(ch)) in_word = false;
                else if (!in_word) in_word = true, n[WORDS]++;
            }
        }
        cmd_close(f, *list);
        print(n, files ? *list : NULL);
        for (int i = 0; i < KINDS; i++)
            total[i] = i == LONGEST ? (n[i] > total[i] ? n[i] : total[i]) : total[i] + n[i];
    }
    if (files > 1) print(total, "total");
    return cmd_finish();
}
