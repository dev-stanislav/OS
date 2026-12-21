/* stat - show everything about a file. */
#include <cmd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: stat [-L] [-c format] file...\n"
    "Show size, owner, permissions and times of files.\n\n"
    "  -L  follow symbolic links\n"
    "  -c  print only the given text, where\n"
    "      %n name        %s size        %b blocks      %B block size\n"
    "      %F type        %a octal mode  %A mode        %h links\n"
    "      %u %U user     %g %G group    %i file number %d device\n"
    "      %t %T major and minor number  %N name and link target\n"
    "      %x %X access   %y %Y change of contents   %z %Z change of status\n"
    "      %w %W creation (capital letters: seconds since 1970)\n";

static const char *type_name(const struct stat *st)
{
    switch (cmd_type_char(st->st_mode)) {
    case 'd': return "directory";
    case 'l': return "symbolic link";
    case 'c': return "character device";
    case 'b': return "block device";
    case 'p': return "pipe";
    case 's': return "socket";
    }
    return st->st_size ? "regular file" : "regular empty file";
}

static void add_time(struct cbuf *b, struct timespec t)
{
    char text[64];
    struct tm tm;
    time_t s = t.tv_sec;
    if (!localtime_r(&s, &tm)) {
        cbuf_printf(b, "%lld", (long long)s);
        return;
    }
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm);
    cbuf_printf(b, "%s.%09ld ", text, (long)t.tv_nsec);
    strftime(text, sizeof(text), "%z", &tm);
    cbuf_str(b, text);
}

/* The creation time: MiniOS has it in struct stat, other systems may not. */
static struct timespec born(const struct stat *st)
{
#ifdef __minios__
    return st->st_birthtim;
#else
    (void)st;
    return (struct timespec){0};
#endif
}

static void add_name(struct cbuf *b, const char *path, const struct stat *st)
{
    char target[1100];
    ssize_t n = S_ISLNK(st->st_mode) ? readlink(path, target, sizeof(target)) : -1;
    cbuf_str(b, path);
    if (n >= 0) cbuf_str(b, " -> "), cbuf_add(b, target, n);
}

static void formatted(const char *f, const char *path, const struct stat *st)
{
    char mode[11];
    struct cbuf b = {0};
    for (; *f; f++) {
        if (*f != '%' || !f[1]) {
            putchar(*f);
            continue;
        }
        /* A width as in "%-8s". */
        const char *digits = f + 1 + (f[1] == '-');
        int width = 0;
        while (*digits >= '0' && *digits <= '9' && width < 1000) width = width * 10 + *digits++ - '0';
        bool left = f[1] == '-';
        if (!*digits) digits = f + 1, width = 0;
        f = digits;
        cbuf_reset(&b);
        switch (*f) {
        case 'n': cbuf_str(&b, path); break;
        case 'N': add_name(&b, path, st); break;
        case 's': cbuf_printf(&b, "%lld", (long long)st->st_size); break;
        case 'b': cbuf_printf(&b, "%lld", (long long)st->st_blocks); break;
        case 'B': cbuf_printf(&b, "512"); break;
        case 'o': cbuf_printf(&b, "%lu", (unsigned long)st->st_blksize); break;
        case 'F': cbuf_str(&b, type_name(st)); break;
        case 'a': cbuf_printf(&b, "%o", (unsigned)st->st_mode & 07777); break;
        case 'A': cbuf_str(&b, cmd_mode_string(mode, st->st_mode)); break;
        case 'f': cbuf_printf(&b, "%x", (unsigned)st->st_mode); break;
        case 'h': cbuf_printf(&b, "%lu", (unsigned long)st->st_nlink); break;
        case 'u': cbuf_printf(&b, "%u", (unsigned)st->st_uid); break;
        case 'U': cbuf_str(&b, cmd_uid_name(st->st_uid)); break;
        case 'g': cbuf_printf(&b, "%u", (unsigned)st->st_gid); break;
        case 'G': cbuf_str(&b, cmd_gid_name(st->st_gid)); break;
        case 'i': cbuf_printf(&b, "%llu", (unsigned long long)st->st_ino); break;
        case 'd': cbuf_printf(&b, "%llu", (unsigned long long)st->st_dev); break;
        case 't': cbuf_printf(&b, "%x", (unsigned)major(st->st_rdev)); break;
        case 'T': cbuf_printf(&b, "%x", (unsigned)minor(st->st_rdev)); break;
        case 'x': add_time(&b, st->st_atim); break;
        case 'y': add_time(&b, st->st_mtim); break;
        case 'z': add_time(&b, st->st_ctim); break;
        case 'w': add_time(&b, born(st)); break;
        case 'X': cbuf_printf(&b, "%lld", (long long)st->st_atim.tv_sec); break;
        case 'Y': cbuf_printf(&b, "%lld", (long long)st->st_mtim.tv_sec); break;
        case 'Z': cbuf_printf(&b, "%lld", (long long)st->st_ctim.tv_sec); break;
        case 'W': cbuf_printf(&b, "%lld", (long long)born(st).tv_sec); break;
        case '%': cbuf_putc(&b, '%'); break;
        default: cbuf_printf(&b, "%%%c", *f);
        }
        printf("%*s", left ? -width : width, b.s);
    }
    cbuf_free(&b);
    putchar('\n');
}

static void everything(const char *path, const struct stat *st)
{
    struct cbuf b = {0};
    cbuf_str(&b, "  File: ");
    add_name(&b, path, st);
    puts(b.s);
    printf("  Size: %-12lld Blocks: %-8lld IO block: %-6lu %s\n", (long long)st->st_size,
           (long long)st->st_blocks, (unsigned long)st->st_blksize, type_name(st));
    printf("Device: %-12llu Number: %-8llu Links: %lu", (unsigned long long)st->st_dev,
           (unsigned long long)st->st_ino, (unsigned long)st->st_nlink);
    if (S_ISCHR(st->st_mode) || S_ISBLK(st->st_mode))
        printf("   Device type: %u,%u", (unsigned)major(st->st_rdev), (unsigned)minor(st->st_rdev));
    char mode[11];
    printf("\n  Mode: %04o/%s   Owner: %u/%s   Group: %u/%s\n", (unsigned)st->st_mode & 07777,
           cmd_mode_string(mode, st->st_mode), (unsigned)st->st_uid, cmd_uid_name(st->st_uid),
           (unsigned)st->st_gid, cmd_gid_name(st->st_gid));
    cbuf_reset(&b);
    cbuf_str(&b, "Access: "), add_time(&b, st->st_atim);
    cbuf_str(&b, "\nModify: "), add_time(&b, st->st_mtim);
    cbuf_str(&b, "\nChange: "), add_time(&b, st->st_ctim);
    if (born(st).tv_sec) cbuf_str(&b, "\n Birth: "), add_time(&b, born(st));
    puts(b.s);
    cbuf_free(&b);
}

int main(int argc, char **argv)
{
    const char *format = NULL;
    bool follow = false;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "Lc:", "dereference:L format:c")) != -1) {
        if (c == 'L') follow = true;
        if (c == 'c') format = cmd_optarg;
    }
    if (cmd_optind >= argc) cmd_usage("missing file name");
    for (int i = cmd_optind; i < argc; i++) {
        struct stat st;
        if (follow ? stat(argv[i], &st) : lstat(argv[i], &st)) cmd_err("%s", argv[i]);
        else if (format) formatted(format, argv[i], &st);
        else everything(argv[i], &st);
    }
    return cmd_finish();
}
