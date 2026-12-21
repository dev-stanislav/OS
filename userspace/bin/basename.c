/* basename - the last part of a path. */
#include <cmd.h>
#include <string.h>

static const char help[] =
    "Usage: basename path [suffix]\n"
    "       basename -a [-s suffix] path...\n"
    "Print the last component of a path, without the suffix.\n";

static void print(const char *path, const char *suffix)
{
    size_t n = strlen(path), start;
    while (n > 1 && path[n - 1] == '/') n--;
    for (start = n; start > 0 && path[start - 1] != '/';) start--;
    if (start == n && n) start = n - 1;                 /* "/" */
    size_t len = n - start, cut = suffix ? strlen(suffix) : 0;
    if (cut && cut < len && !memcmp(path + n - cut, suffix, cut)) len -= cut;
    printf("%.*s\n", (int)len, path + start);
}

int main(int argc, char **argv)
{
    int c;
    bool many = false;
    const char *suffix = NULL;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "+as:", "multiple:a suffix:s")) != -1) {
        many = true;
        if (c == 's') suffix = cmd_optarg;
    }
    int n = argc - cmd_optind;
    if (!n) cmd_usage("missing path");
    if (!many && n > 2) cmd_usage("too many arguments");
    if (!many) print(argv[cmd_optind], n == 2 ? argv[cmd_optind + 1] : NULL);
    else for (int i = cmd_optind; i < argc; i++) print(argv[i], suffix);
    return cmd_finish();
}
