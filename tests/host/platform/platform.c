/* MiniOS system interfaces on top of Linux, for native tests only. */
#define _GNU_SOURCE
#include <minios.h>

#include <errno.h>
#include <pthread.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <time.h>

int minios_shm_create(const char *name, size_t size)
{
    int fd = memfd_create(name, MFD_CLOEXEC);
    if (fd >= 0 && ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

pid_t minios_spawn(const struct spawn_args *a)
{
    int report[2];
    if (pipe2(report, O_CLOEXEC) < 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        if (a->flags & SPAWN_SETSID) setsid();
        if (a->flags & SPAWN_SETPGID) setpgid(0, a->pgid);
        if (a->flags & SPAWN_SETNICE) setpriority(PRIO_PROCESS, 0, a->nice);
        if (a->cwd && chdir(a->cwd) < 0) goto fail;
        if (a->fdmap) {
            int high = 200;             /* first out of the way, then into place */
            for (uint32_t i = 0; i < a->nfdmap; i++)
                if (fcntl(a->fdmap[i].parent_fd, F_DUPFD_CLOEXEC, high + (int)i) < 0) goto fail;
            for (uint32_t i = 0; i < a->nfdmap; i++) dup2(high + (int)i, a->fdmap[i].child_fd);
            for (int fd = 0; fd < high; fd++) {
                int keep = fd == report[1];
                for (uint32_t i = 0; i < a->nfdmap; i++) keep |= a->fdmap[i].child_fd == fd;
                if (!keep) close(fd);
            }
        }
        execve(a->path, a->argv, a->envp ? a->envp : environ);
    fail:;
        int error = errno;
        if (write(report[1], &error, sizeof(error)) < 0) _exit(126);
        _exit(127);
    }
    close(report[1]);
    int error = 0;
    if (pid > 0 && read(report[0], &error, sizeof(error)) == sizeof(error)) {
        waitpid(pid, NULL, 0);
        errno = error;
        pid = -1;
    }
    close(report[0]);
    return pid;
}

/* inotify records are translated by a small thread per watch. */
struct watch {
    int inotify, out;
};
static void *watch_thread(void *arg)
{
    struct watch w = *(struct watch *)arg;
    free(arg);
    char buf[8192] __attribute__((aligned(8)));
    for (;;) {
        ssize_t n = read(w.inotify, buf, sizeof(buf));
        if (n <= 0) break;
        for (char *p = buf; p < buf + n;) {
            struct inotify_event *e = (struct inotify_event *)p;
            struct fs_event out = {0};
            if (e->mask & (IN_CREATE | IN_MOVED_TO)) out.mask |= FSW_CREATE;
            if (e->mask & (IN_DELETE | IN_MOVED_FROM | IN_DELETE_SELF)) out.mask |= FSW_DELETE;
            if (e->mask & (IN_MODIFY | IN_CLOSE_WRITE)) out.mask |= FSW_MODIFY;
            if (e->mask & IN_ATTRIB) out.mask |= FSW_ATTRIB;
            if (e->mask & (IN_MOVED_FROM | IN_MOVED_TO | IN_MOVE_SELF)) out.mask |= FSW_RENAME;
            if (e->len) snprintf(out.name, sizeof(out.name), "%s", e->name);
            out.name_len = (uint32_t)strlen(out.name);
            if (out.mask && send(w.out, &out, sizeof(out), MSG_NOSIGNAL) < 0) goto done;
            p += sizeof(*e) + e->len;
        }
    }
done:
    close(w.inotify);
    close(w.out);
    return NULL;
}
int minios_fs_watch(const char *path, uint32_t mask)
{
    int fds[2], in = inotify_init1(IN_CLOEXEC);
    if (in < 0) return -1;
    if (inotify_add_watch(in, path, IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB |
                          IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF) < 0 ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, fds) < 0) {
        close(in);
        return -1;
    }
    (void)mask;
    struct watch *w = malloc(sizeof(*w));
    *w = (struct watch){in, fds[1]};
    pthread_t thread;
    pthread_create(&thread, NULL, watch_thread, w);
    pthread_detach(thread);
    return fds[0];
}

/* --- sysinfo: real numbers of the build machine ------------------------------ */
static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
static size_t read_text(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(buf, 1, size - 1, f) : 0;
    buf[n] = 0;
    if (f) fclose(f);
    return n;
}
static uint64_t meminfo(const char *text, const char *key)
{
    const char *p = strstr(text, key);
    return p ? strtoull(p + strlen(key), NULL, 10) * 1024 : 0;
}
static size_t list_processes(struct si_proc *out, size_t max)
{
    size_t count = 0;
    long page = sysconf(_SC_PAGESIZE), hz = sysconf(_SC_CLK_TCK);
    DIR *d = opendir("/proc");
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[300], text[2048];
        int pid = atoi(e->d_name);
        if (pid <= 0) continue;
        snprintf(path, sizeof(path), "/proc/%d/stat", pid);
        if (!read_text(path, text, sizeof(text))) continue;
        char *open = strchr(text, '('), *close = strrchr(text, ')');
        if (!open || !close) continue;
        if (count < max) {
            struct si_proc *p = &out[count];
            unsigned long long ut = 0, st = 0, start = 0, vsize = 0;
            long rss = 0, threads = 1;
            memset(p, 0, sizeof(*p));
            p->pid = pid;
            snprintf(p->name, sizeof(p->name), "%.*s", (int)(close - open - 1), open + 1);
            sscanf(close + 2, "%c %d %d %d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %ld %*d %llu %llu %ld",
                   &p->state, &p->ppid, &p->pgid, &p->sid, &ut, &st, &threads, &start, &vsize, &rss);
            struct stat s;
            snprintf(path, sizeof(path), "/proc/%d", pid);
            if (!stat(path, &s)) p->uid = s.st_uid, p->gid = s.st_gid;
            p->threads = (uint16_t)threads;
            p->user_ns = ut * (1000000000ull / (unsigned long long)hz);
            p->system_ns = st * (1000000000ull / (unsigned long long)hz);
            p->start_ns = start * (1000000000ull / (unsigned long long)hz);
            p->vsize = vsize;
            p->rss = (uint64_t)rss * (uint64_t)page;
        }
        count++;
    }
    if (d) closedir(d);
    return count;
}
static ssize_t answer(void *buf, size_t size, const void *record, size_t n)
{
    if (buf && size >= n) memcpy(buf, record, n);
    return (ssize_t)n;
}
ssize_t minios_sysinfo(int what, void *buf, size_t size, uintptr_t arg)
{
    char text[8192];
    (void)arg;
    switch (what) {
    case SYSINFO_SYSTEM: {
        struct si_system s = {.os_name = "MiniOS", .version = "0.0.0", .build = "native test",
                              .bootloader = "none", .cpu_mhz = 1000, .ncpu = 1};
        struct utsname u;
        uname(&u);
        snprintf(s.arch, sizeof(s.arch), "%.15s", u.machine);
        snprintf(s.hostname, sizeof(s.hostname), "%.63s", u.nodename);
        read_text("/proc/meminfo", text, sizeof(text));
        s.total_ram = meminfo(text, "MemTotal:");
        s.uptime_ns = now_ns();
        s.boot_time = time(NULL) - (int64_t)(s.uptime_ns / 1000000000u);
        return answer(buf, size, &s, sizeof(s));
    }
    case SYSINFO_MEMORY: {
        struct si_memory m = {0};
        read_text("/proc/meminfo", text, sizeof(text));
        m.total = meminfo(text, "MemTotal:");
        m.free = meminfo(text, "MemFree:");
        m.cache = meminfo(text, "\nCached:");
        m.kernel_heap = meminfo(text, "Slab:");
        m.page_tables = meminfo(text, "PageTables:");
        m.user = meminfo(text, "AnonPages:");
        m.shared = meminfo(text, "Shmem:");
        return answer(buf, size, &m, sizeof(m));
    }
    case SYSINFO_CPU: {
        struct si_cpu c = {0};
        unsigned long long user = 0, nice = 0, system = 0, idle = 0;
        read_text("/proc/stat", text, sizeof(text));
        sscanf(text, "cpu %llu %llu %llu %llu", &user, &nice, &system, &idle);
        c.user_ns = (user + nice) * 10000000ull;
        c.system_ns = system * 10000000ull;
        c.idle_ns = idle * 10000000ull;
        return answer(buf, size, &c, sizeof(c));
    }
    case SYSINFO_PROCS:
        return (ssize_t)(list_processes(buf, size / sizeof(struct si_proc)) * sizeof(struct si_proc));
    default:
        return 0;                       /* an empty list */
    }
}
void *minios_sysinfo_list(int what, size_t record, uintptr_t arg, size_t *count)
{
    ssize_t need = minios_sysinfo(what, NULL, 0, arg);
    *count = 0;
    if (need < 0) return NULL;
    size_t size = (size_t)need + 16 * record;
    void *list = calloc(1, size);
    ssize_t got = minios_sysinfo(what, list, size, arg);
    if (got > (ssize_t)size) got = (ssize_t)size;
    *count = got > 0 ? (size_t)got / record : 0;
    return list;
}

static int unsupported(void) { errno = ENOSYS; return -1; }
int minios_mount(const char *s, const char *t, const char *f, uint32_t fl, const char *o)
{
    (void)s; (void)t; (void)f; (void)fl; (void)o;
    return unsupported();
}
int minios_umount(const char *t, uint32_t fl) { (void)t; (void)fl; return unsupported(); }
ssize_t minios_klog_read(char *buf, size_t size)
{
    return snprintf(buf, size, "[    0.000000] host: native test\n");
}
int minios_klog_write(const char *line) { fprintf(stderr, "klog: %s\n", line); return 0; }
int minios_reboot(int command) { fprintf(stderr, "reboot(%d) requested\n", command); return 0; }
