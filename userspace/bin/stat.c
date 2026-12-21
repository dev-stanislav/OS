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

static void put_time(struct timespec t)
{
    char text[64];
    struct tm tm;
    time_t s = t.tv_sec;
    if (!localtime_r(&s, &tm)) {
        printf("%lld", (long long)s);
        return;
    }
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm);
    printf("%s.%09ld ", text, (long)t.tv_nsec);
    strftime(text, sizeof(text), "%z", &tm);
    fputs(text, stdout);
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

static void put_name(const char *path, const struct stat *st)
{
    char target[1100];
    ssize_t n = S_ISLNK(st->st_mode) ? readlink(path, target, sizeof(target)) : -1;
    fputs(path, stdout);
    if (n >= 0) printf(" -> %.*s", (int)n, target);
}

static void formatted(const char *f, const char *path, const struct stat *st)
{
    char mode[11];
    for (; *f; f++) {
        if (*f != '%' || !f[1]) {
            putchar(*f);
            continue;
        }
        switch (*++f) {
        case 'n': fputs(path, stdout); break;
        case 'N': put_name(path, st); break;
        case 's': printf("%lld", (long long)st->st_size); break;
        case 'b': printf("%lld", (long long)st->st_blocks); break;
        case 'B': printf("512"); break;
        case 'o': printf("%lu", (unsigned long)st->st_blksize); break;
        case 'F': fputs(type_name(st), stdout); break;
        case 'a': printf("%o", (unsigned)st->st_mode & 07777); break;
        case 'A': fputs(cmd_mode_string(mode, st->st_mode), stdout); break;
        case 'f': printf("%x", (unsigned)st->st_mode); break;
        case 'h': printf("%lu", (unsigned long)st->st_nlink); break;
        case 'u': printf("%u", (unsigned)st->st_uid); break;
        case 'U': fputs(cmd_uid_name(st->st_uid), stdout); break;
        case 'g': printf("%u", (unsigned)st->st_gid); break;
        case 'G': fputs(cmd_gid_name(st->st_gid), stdout); break;
        case 'i': printf("%llu", (unsigned long long)st->st_ino); break;
        case 'd': printf("%llu", (unsigned long long)st->st_dev); break;
        case 't': printf("%x", (unsigned)major(st->st_rdev)); break;
        case 'T': printf("%x", (unsigned)minor(st->st_rdev)); break;
        case 'x': put_time(st->st_atim); break;
        case 'y': put_time(st->st_mtim); break;
        case 'z': put_time(st->st_ctim); break;
        case 'w': put_time(born(st)); break;
        case 'X': printf("%lld", (long long)st->st_atim.tv_sec); break;
        case 'Y': printf("%lld", (long long)st->st_mtim.tv_sec); break;
        case 'Z': printf("%lld", (long long)st->st_ctim.tv_sec); break;
        case 'W': printf("%lld", (long long)born(st).tv_sec); break;
        case '%': putchar('%'); break;
        default: printf("%%%c", *f);
        }
    }
    putchar('\n');
}

static void everything(const char *path, const struct stat *st)
{
    printf("  File: ");
    put_name(path, st);
    printf("\n  Size: %-12lld Blocks: %-8lld IO block: %-6lu %s\n", (long long)st->st_size,
           (long long)st->st_blocks, (unsigned long)st->st_blksize, type_name(st));
    printf("Device: %-12llu Number: %-8llu Links: %lu", (unsigned long long)st->st_dev,
           (unsigned long long)st->st_ino, (unsigned long)st->st_nlink);
    if (S_ISCHR(st->st_mode) || S_ISBLK(st->st_mode))
        printf("   Device type: %u,%u", (unsigned)major(st->st_rdev), (unsigned)minor(st->st_rdev));
    char mode[11];
    printf("\n  Mode: %04o/%s   Owner: %u/%s   Group: %u/%s\n", (unsigned)st->st_mode & 07777,
           cmd_mode_string(mode, st->st_mode), (unsigned)st->st_uid, cmd_uid_name(st->st_uid),
           (unsigned)st->st_gid, cmd_gid_name(st->st_gid));
    printf("Access: "), put_time(st->st_atim);
    printf("\nModify: "), put_time(st->st_mtim);
    printf("\nChange: "), put_time(st->st_ctim);
    if (born(st).tv_sec) printf("\n Birth: "), put_time(born(st));
    putchar('\n');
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
