/* Terminals and pseudo-terminals. */
#include <dirent.h>
#include <fcntl.h>
#include <pty.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include "libc.h"

int tcgetattr(int fd, struct termios *tio) { return ioctl(fd, TCGETS, tio); }
int tcsetattr(int fd, int when, const struct termios *tio)
{
    if (when < 0 || when > 2) {
        errno = EINVAL;
        return -1;
    }
    return ioctl(fd, (unsigned long)(TCSETS + when), tio);
}
void cfmakeraw(struct termios *t)
{
    t->c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t->c_oflag &= ~(tcflag_t)OPOST;
    t->c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t->c_cflag = (t->c_cflag & ~(tcflag_t)(CSIZE | PARENB)) | CS8;
    t->c_cc[VMIN] = 1;
    t->c_cc[VTIME] = 0;
}
speed_t cfgetispeed(const struct termios *t) { return t->c_ispeed; }
speed_t cfgetospeed(const struct termios *t) { return t->c_ospeed; }
int cfsetispeed(struct termios *t, speed_t s) { return t->c_ispeed = s, 0; }
int cfsetospeed(struct termios *t, speed_t s) { return t->c_ospeed = s, 0; }
int cfsetspeed(struct termios *t, speed_t s) { return t->c_ispeed = t->c_ospeed = s, 0; }
pid_t tcgetsid(int fd)
{
    int sid;
    return ioctl(fd, TIOCGSID, &sid) < 0 ? -1 : sid;
}
int tcgetwinsize(int fd, struct winsize *ws) { return ioctl(fd, TIOCGWINSZ, ws); }
int tcsetwinsize(int fd, const struct winsize *ws) { return ioctl(fd, TIOCSWINSZ, ws); }
int isatty(int fd)
{
    struct termios t;
    return ioctl(fd, TCGETS, &t) == 0;
}

/* Finds the device node with the same identity in /dev or /dev/pts. */
static int search(const char *dir, const struct stat *want, char *buf, size_t size)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = ENODEV;
    while (d && (e = readdir(d))) {
        struct stat st;
        if (e->d_type != DT_CHR && e->d_type != DT_UNKNOWN) continue;
        int n = snprintf(buf, size, "%s/%s", dir, e->d_name);
        if (!strcmp(e->d_name, "tty")) continue;        /* alias of the ctty */
        if (n < 0 || (size_t)n >= size || lstat(buf, &st) < 0) continue;
        if (S_ISCHR(st.st_mode) && st.st_rdev == want->st_rdev && st.st_dev == want->st_dev &&
            st.st_ino == want->st_ino) {
            found = 0;
            break;
        }
    }
    if (d) closedir(d);
    return found;
}
int ttyname_r(int fd, char *buf, size_t size)
{
    struct stat st;
    if (!isatty(fd)) return errno;
    if (fstat(fd, &st) < 0) return errno;
    int r = search("/dev/pts", &st, buf, size);
    return r ? search("/dev", &st, buf, size) : 0;
}
char *ttyname(int fd)
{
    static char name[64];
    int r = ttyname_r(fd, name, sizeof(name));
    if (!r) return name;
    errno = r;
    return 0;
}
char *ctermid(char *s)
{
    static char buf[10];
    return strcpy(s ? s : buf, "/dev/tty");
}

int posix_openpt(int flags) { return open("/dev/ptmx", flags); }
int grantpt(int fd)
{
    uint32_t n;                         /* slaves already belong to the opener */
    return ioctl(fd, TIOCGPTN, &n);
}
int unlockpt(int fd) { return grantpt(fd); }
int ptsname_r(int fd, char *buf, size_t size)
{
    uint32_t n;
    if (ioctl(fd, TIOCGPTN, &n) < 0) return errno;
    int len = snprintf(buf, size, "/dev/pts/%u", n);
    return len >= 0 && (size_t)len < size ? 0 : ERANGE;
}
char *ptsname(int fd)
{
    static char name[32];
    int r = ptsname_r(fd, name, sizeof(name));
    if (!r) return name;
    errno = r;
    return 0;
}

int openpty(int *master, int *slave, char *name, const struct termios *tio,
            const struct winsize *ws)
{
    char path[32];
    int m = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC), s;
    if (m < 0) return -1;
    if ((errno = ptsname_r(m, path, sizeof(path))) ||
        (s = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC)) < 0) {
        int saved = errno;
        close(m);
        errno = saved;
        return -1;
    }
    if (tio) tcsetattr(s, TCSANOW, tio);
    if (ws) ioctl(s, TIOCSWINSZ, ws);
    if (name) strcpy(name, path);
    *master = m;
    *slave = s;
    return 0;
}
int login_tty(int fd)
{
    setsid();
    if (ioctl(fd, TIOCSCTTY, 0) < 0) return -1;
    for (int i = 0; i < 3; i++)
        if (dup2(fd, i) < 0) return -1;
    fcntl(0, F_SETFD, 0), fcntl(1, F_SETFD, 0), fcntl(2, F_SETFD, 0);
    if (fd > 2) close(fd);
    return 0;
}
pid_t forkpty(int *master, char *name, const struct termios *tio, const struct winsize *ws)
{
    int m, s;
    if (openpty(&m, &s, name, tio, ws) < 0) return -1;
    pid_t pid = fork();
    if (!pid) {
        close(m);
        if (login_tty(s) < 0) _exit(127);
        return 0;
    }
    int saved = errno;
    close(s);
    if (pid < 0) close(m);
    else *master = m;
    errno = saved;
    return pid;
}

char *getpass(const char *prompt)
{
    static char line[128];
    struct termios old, raw;
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    int tty = !tcgetattr(fd, &old);
    if (tty) {
        raw = old;
        raw.c_lflag = (raw.c_lflag & ~(tcflag_t)(ECHO | ECHOE | ECHOK)) | ECHONL | ICANON | ISIG;
        tcsetattr(fd, TCSAFLUSH, &raw);
    }
    write(fd, prompt, strlen(prompt));
    ssize_t n = read(fd, line, sizeof(line) - 1);
    if (tty) tcsetattr(fd, TCSAFLUSH, &old);
    close(fd);
    if (n < 0) return 0;
    if (n && line[n - 1] == '\n') n--;
    line[n] = 0;
    return line;
}
