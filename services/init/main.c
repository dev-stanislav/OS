/* Process 1.  See docs/COMMANDS.md for the services file, the control
 * protocol and the start options.
 *
 *   SIGTERM  power off      SIGINT  restart      SIGUSR2  halt */
#include "init.h"

#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <minios/syscall.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef TIOCBOOTPROGRESS                        /* tests run on another system */
#define TIOCBOOTPROGRESS 0x5480
#endif

static const char *root = "";                   /* $INIT_ROOT in tests */
static int signal_pipe[2];
static enum power requested;

const char *sys_path(const char *path)
{
    static char buffers[8][256];
    static int next;
    char *out = buffers[next++ % 8];
    snprintf(out, sizeof(buffers[0]), "%s%s", root, path);
    return out;
}

int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void request_power(enum power what, const char *who)
{
    static const char *const names[] = {"", "restart", "power off", "halt"};
    if (requested) return;
    log_init("%s requested by %s", names[what], who);
    requested = what;
}

static void on_signal(int sig)
{
    int saved = errno;
    char c = (char)sig;
    if (write(signal_pipe[1], &c, 1) < 0) {}    /* full: init wakes up anyway */
    errno = saved;
}

static void open_console(void)
{
    /* The kernel usually did this; without it messages would be lost. */
    if (fcntl(0, F_GETFD) >= 0) return;
    int fd = open("/dev/console", O_RDWR);
    if (fd < 0) return;
    for (int i = 0; i < 3; i++) if (fd != i) dup2(fd, i);
    if (fd > 2) close(fd);
}

/* Moves the bar of the kernel's boot screen.  At 100 the console shows text. */
void boot_screen(int percent)
{
    static int shown;
    if (percent <= shown) return;
    shown = percent;
    int fd = open(sys_path("/dev/console"), O_WRONLY | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return;
    ioctl(fd, TIOCBOOTPROGRESS, percent);
    close(fd);
}

static bool is_mounted(const char *target)
{
    size_t n = 0;
    struct si_mount *m = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*m), 0, &n);
    bool found = false;
    for (size_t i = 0; i < n; i++) found = found || !strcmp(m[i].target, target);
    free(m);
    return found;
}

static void mount_filesystems(void)
{
    struct cmd_fstab e;
    if (!is_mounted("/Temporary") &&
        minios_mount("tmpfs", sys_path("/Temporary"), "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777"))
        log_alert("cannot mount /Temporary: %s", strerror(errno));
    FILE *f = cmd_config_open("fstab");
    while (f && cmd_fstab_next(f, &e)) {
        struct cbuf rest = {0};
        uint32_t flags = 0;
        char options[132];
        snprintf(options, sizeof(options), ",%s,", e.options);
        if (strstr(options, ",noauto,") || is_mounted(e.target)) continue;
        cbuf_reset(&rest);
        cmd_mount_options(e.options, &flags, &rest);
        cmd_mkdirs(sys_path(e.target), 0755);
        if (minios_mount(e.source, sys_path(e.target), e.fstype, flags, rest.s))
            log_alert("cannot mount %s on %s: %s", e.source, e.target, strerror(errno));
        cbuf_free(&rest);
    }
    if (f) fclose(f);
}

/* First line of a configuration file, or false. */
static bool read_setting(const char *file, char *out, size_t size)
{
    FILE *f = cmd_config_open(file);
    bool ok = f && fgets(out, (int)size, f);
    if (f) fclose(f);
    if (!ok) return false;
    out[strcspn(out, " \t\r\n")] = 0;
    return out[0] != 0;
}

static void prepare_system(void)
{
    char text[64], zone[64];
    /* Programs of all users have their sockets here; only the owner may remove one. */
    const char *path = sys_path("/Temporary/run");
    if (mkdir(path, 0755) && errno != EEXIST) log_alert("%s: %s", path, strerror(errno));
    chmod(path, 01777);
    if (!read_setting("hostname", text, sizeof(text))) strcpy(text, "minios");
    if (getpid() == 1 && sethostname(text, strlen(text))) log_alert("cannot set the host name: %s", strerror(errno));

    /* The user's choice lives in /Library, the default in /System. */
    path = sys_path("/Library/Preferences/timezone");
    if (access(path, F_OK) && read_setting("timezone", zone, sizeof(zone))) {
        FILE *f = fopen(path, "w");
        if (f) fprintf(f, "%s\n", zone), fclose(f);
    }
    tzset();

    struct cmd_user u;
    FILE *f = cmd_config_open("passwd");
    while (f && cmd_user_next(f, &u)) {
        if (u.home[0] != '/' || !u.home[1] || (u.uid && u.uid < 1000)) continue;
        if (!access(sys_path(u.home), F_OK)) continue;
        if (cmd_create_home(&u, sys_path(u.home))) log_init("created %s", u.home);
        else log_alert("cannot create %s: %s", u.home, strerror(errno));
    }
    if (f) fclose(f);
}

/* "graphical" needs a screen and everything that draws on it. */
static bool has_graphics(void)
{
    static const char *const off[] = {"text", "single", "recovery", "test"};
    static const char *const needed[] = {
        "/dev/fb0", "/System/Services/windowserver", "/System/Services/loginwindow",
    };
    for (size_t i = 0; i < CMD_COUNT(off); i++) if (boot_option(off[i])) return false;
    for (size_t i = 0; i < CMD_COUNT(needed); i++) if (access(sys_path(needed[i]), F_OK)) return false;
    return true;
}

static void single_user(void)
{
    struct service shell = {.name = "single", .user = "root", .tty = "/dev/console", .term = "xterm",
                            .argv = {"/System/Commands/sh", "-l", NULL}};
    log_alert("single-user mode: leave the shell to go on");
    pid_t pid = run_program(&shell, -1), done;
    if (pid < 0) return;
    while ((done = waitpid(-1, NULL, 0)) != pid && (done > 0 || errno == EINTR)) {}
}

static void shut_down(void)
{
    static const int commands[] = {0, REBOOT_RESTART, REBOOT_POWEROFF, REBOOT_HALT};
    size_t n = 0;
    log_init("stopping");
    stop_everything();
    log_init("all processes ended");
    log_close();
    sync();
    struct si_mount *m = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*m), 0, &n);
    for (size_t i = n; i-- > 0;) {
        if (!strcmp(m[i].target, "/") || !strcmp(m[i].target, "/dev")) continue;
        if (minios_umount(m[i].target, 0)) minios_mount(m[i].source, m[i].target, m[i].fstype,
                                                       m[i].flags | MS_REMOUNT | MS_RDONLY, "");
    }
    free(m);
    if (minios_mount("none", "/", "", MS_REMOUNT | MS_RDONLY, "")) {
        char text[128];
        snprintf(text, sizeof(text), "init: cannot make the root filesystem read-only: %s", strerror(errno));
        minios_klog_write(text);
    }
    sync();
    minios_reboot(commands[requested]);
    minios_klog_write("init: the machine cannot do this; it is safe to switch it off");
    if (getpid() != 1) exit(0);
    for (;;) pause();
}

static void main_loop(void)
{
    while (!requested) {
        struct pollfd p[2 + 9 + MAX_SERVICES];
        struct service *reader[MAX_SERVICES];
        int64_t next = run_timers();
        int n = 0, readers = 0;
        p[n++] = (struct pollfd){.fd = signal_pipe[0], .events = POLLIN};
        int control = control_poll(p + n);
        n += control;
        for (int i = 0; i < service_count; i++) {
            if (services[i].out < 0) continue;
            reader[readers++] = &services[i];
            p[n++] = (struct pollfd){.fd = services[i].out, .events = POLLIN};
        }
        int64_t wait = next < 0 ? -1 : next - now_ms();
        if (poll(p, n, next < 0 ? -1 : wait < 0 ? 0 : wait > 60000 ? 60000 : (int)wait) < 0) {
            if (errno != EINTR) log_alert("poll: %s", strerror(errno)), sleep(1);
            continue;
        }
        for (int i = 0; i < readers; i++) if (p[1 + control + i].revents) service_output(reader[i]);
        if (p[0].revents) {
            char signals[64];
            ssize_t got = read(signal_pipe[0], signals, sizeof(signals));
            for (ssize_t i = 0; i < got; i++) {
                if (signals[i] == SIGTERM) request_power(POWER_OFF, "signal");
                if (signals[i] == SIGINT) request_power(POWER_RESTART, "signal");
                if (signals[i] == SIGUSR2) request_power(POWER_HALT, "signal");
            }
            reap();
        }
        control_events(p + 1, control);
    }
}

int main(int argc, char **argv)
{
    static const int handled[] = {SIGCHLD, SIGTERM, SIGINT, SIGUSR2};
    static const int ignored[] = {SIGHUP, SIGPIPE, SIGQUIT, SIGUSR1, SIGTSTP, SIGTTIN, SIGTTOU};
    cmd_name = "init";
    if (getpid() != 1) {
        if (!getenv("INIT_ROOT")) {
            fputs("init: this is process 1 and cannot be started by hand; see service --help\n", stderr);
            return 1;
        }
        root = getenv("INIT_ROOT");
    }
    umask(022);
    open_console();
    setenv("PATH", "/System/Commands", 1);
    if (pipe2(signal_pipe, O_CLOEXEC | O_NONBLOCK)) cmd_die(1, "pipe");
    for (size_t i = 0; i < CMD_COUNT(ignored); i++) signal(ignored[i], SIG_IGN);
    for (size_t i = 0; i < CMD_COUNT(handled); i++) {
        struct sigaction action = {.sa_handler = on_signal, .sa_flags = SA_RESTART};
        sigaction(handled[i], &action, NULL);
    }
    load_command_line();
    log_open();
    mount_filesystems();
    boot_screen(55);
    prepare_system();
    log_init("system start");
    if (boot_option("single")) boot_screen(100), single_user();
    graphical = has_graphics();
    control_open();
    load_services();
    apply_conditions();
    /* The window server takes the screen when it is ready to draw. */
    if (!graphical) boot_screen(100);
    main_loop();
    shut_down();
    return 0;
}
