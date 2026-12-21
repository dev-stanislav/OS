/* base64 - encode bytes as text and back. */
#include <cmd.h>
#include <ctype.h>
#include <string.h>

static const char help[] =
    "Usage: base64 [-d [-i]] [-w COLUMNS] [file]\n"
    "Encode a file (or the input) as text, or decode it.\n\n"
    "  -d  decode   -i  skip other characters when decoding\n"
    "  -w COLUMNS  length of the lines (76), 0 for a single line\n";

static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void encode(FILE *f, long long width)
{
    unsigned char in[3];
    long long column = 0;
    size_t n;
    while ((n = fread(in, 1, 3, f)) > 0) {
        uint32_t v = in[0] << 16 | (n > 1 ? in[1] << 8 : 0) | (n > 2 ? in[2] : 0);
        for (size_t i = 0; i < 4; i++) {
            putchar(i <= n ? alphabet[v >> (18 - 6 * i) & 63] : '=');
            if (width && ++column == width) putchar('\n'), column = 0;
        }
    }
    if (column) putchar('\n');
}

static bool decode(FILE *f, bool ignore)
{
    uint32_t v = 0;
    int bits = 0, padding = 0, c, count = 0;
    while ((c = getc(f)) != EOF) {
        const char *hit = c ? strchr(alphabet, c) : NULL;
        if (c == '=') padding++;
        else if (hit && !padding) {
            v = v << 6 | (uint32_t)(hit - alphabet);
            bits += 6;
            count++;
            if (bits >= 8) putchar(v >> (bits -= 8) & 0xff);
        } else if (!isspace(c) && !ignore) return false;
    }
    /* "QQ" without padding is accepted, a lone character is not. */
    return count % 4 != 1 && padding <= 2 && (!padding || (count + padding) % 4 == 0);
}

int main(int argc, char **argv)
{
    int c;
    long long width = 76;
    bool decoding = false, ignore = false;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "dDiw:", "decode:d ignore-garbage:i wrap:w")) != -1) {
        if (c == 'd' || c == 'D') decoding = true;
        if (c == 'i') ignore = true;
        if (c == 'w' && !cmd_number(cmd_optarg, 0, 1 << 30, &width)) cmd_usage("-w needs a number");
    }
    if (argc - cmd_optind > 1) cmd_usage("only one file is possible");
    const char *name = cmd_optind < argc ? argv[cmd_optind] : "-";
    FILE *f = cmd_open(name);
    if (!f) return 1;
    if (!decoding) encode(f, width);
    else if (!decode(f, ignore)) {
        fflush(stdout);
        cmd_errx("invalid input");
    }
    cmd_close(f, name);
    return cmd_finish();
}
