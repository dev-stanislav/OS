/* touch - create files, set their times. */
#include <cmd.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: touch [-acm] [-d date | -t stamp | -r file] file...\n"
    "Set the access and modification time, by default to now.  Missing files\n"
    "are created.\n\n"
    "  -a  only the access time              -m  only the modification time\n"
    "  -c  do not create files               -r  copy the times of a file\n"
    "  -d  '2026-01-31 12:00', 'yesterday', '2 hours ago', '@seconds'\n"
    "  -t  [[CC]YY]MMDDhhmm[.ss]\n";

static bool parse_stamp(const char *s, struct timespec *out)
{
    size_t n = strspn(s, "0123456789");
    int v[6] = {0};
    time_t now = time(NULL);
    struct tm tm = *localtime(&now);
    tm.tm_sec = 0;
    if (s[n] == '.') {
        if (strlen(s + n) != 3 || sscanf(s + n + 1, "%2d", &tm.tm_sec) != 1) return false;
    } else if (s[n]) return false;
    if (n != 8 && n != 10 && n != 12) return false;
    for (size_t i = 0; i < n; i += 2) v[i / 2] = (s[i] - '0') * 10 + (s[i + 1] - '0');
    int *p = v;
    if (n == 12) tm.tm_year = v[0] * 100 + v[1] - 1900, p = v + 2;
    else if (n == 10) tm.tm_year = v[0] < 69 ? v[0] + 100 : v[0], p = v + 1;
    if (p[0] < 1 || p[0] > 12 || p[1] < 1 || p[1] > 31 || p[2] > 23 || p[3] > 59) return false;
    tm.tm_mon = p[0] - 1;
    tm.tm_mday = p[1];
    tm.tm_hour = p[2];
    tm.tm_min = p[3];
    tm.tm_isdst = -1;
    *out = (struct timespec){.tv_sec = mktime(&tm)};
    return true;
}

int main(int argc, char **argv)
{
    bool access_only = false, modify_only = false, no_create = false;
    struct timespec times[2] = {{.tv_nsec = UTIME_NOW}, {.tv_nsec = UTIME_NOW}};
    struct stat st;
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "acmd:t:r:", "date:d reference:r no-create:c")) != -1) {
        if (c == 'a') access_only = true;
        if (c == 'm') modify_only = true;
        if (c == 'c') no_create = true;
        if (c == 'd' && !cmd_parse_date(cmd_optarg, &times[0])) cmd_usage("'%s': unknown date", cmd_optarg);
        if (c == 't' && !parse_stamp(cmd_optarg, &times[0])) cmd_usage("'%s': bad time stamp", cmd_optarg);
        if (c == 'd' || c == 't') times[1] = times[0];
        if (c == 'r') {
            if (stat(cmd_optarg, &st)) cmd_die(1, "%s", cmd_optarg);
            times[0] = st.st_atim;
            times[1] = st.st_mtim;
        }
    }
    if (cmd_optind >= argc) cmd_usage("missing file name");
    if (access_only && !modify_only) times[1].tv_nsec = UTIME_OMIT;
    if (modify_only && !access_only) times[0].tv_nsec = UTIME_OMIT;
    for (int i = cmd_optind; i < argc; i++) {
        if (!utimensat(AT_FDCWD, argv[i], times, 0)) continue;
        if (errno == ENOENT && no_create) continue;
        int fd = errno == ENOENT ? open(argv[i], O_WRONLY | O_CREAT | O_CLOEXEC, 0666) : -1;
        if (fd >= 0) close(fd);
        if (fd < 0 || utimensat(AT_FDCWD, argv[i], times, 0)) cmd_err("%s", argv[i]);
    }
    return cmd_finish();
}
