/* login - start a session on a terminal. */
#include <cmd.h>
#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: login [-f USER | USER]\n"
    "Ask for name and password and start the user's shell.  Init runs it on the\n"
    "text consoles; the end of the shell brings the prompt back.\n\n"
    "  -f USER  no password (only root can do this)\n";

static bool read_name(char *out, size_t size)
{
    struct si_system s;
    char host[65] = "minios";
    const char *tty = ttyname(0);
    if (minios_sysinfo(SYSINFO_SYSTEM, &s, sizeof(s), 0) < (ssize_t)sizeof(s)) strcpy(s.version, "");
    gethostname(host, sizeof(host) - 1);
    printf("\nMiniOS %s  %s  %s\n\n%s login: ", s.version, host, tty ? cmd_basename(tty) : "", host);
    fflush(stdout);
    if (!fgets(out, (int)size, stdin)) return false;
    out[strcspn(out, "\r\n")] = 0;
    return true;
}

static void show_file(const char *file)
{
    char buf[1024];
    size_t n;
    FILE *f = cmd_config_open(file);
    if (!f) return;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, n, stdout);
    fclose(f);
}

static _Noreturn void start(const struct cmd_user *u)
{
    const char *shell = u->shell[0] ? u->shell : "/System/Commands/sh";
    struct cbuf name = {0};
    char *argv[2];
    pid_t pid;
    int status;
    const char *tty = ttyname(0);
    if (tty) {                                  /* the terminal belongs to the user now */
        if (!chown(tty, u->uid, u->gid)) chmod(tty, 0620);
    }
    /* This process stays root to take the terminal back at the end. */
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
    pid = fork();
    if (pid < 0) cmd_die(1, "cannot fork");
    if (pid == 0) {
        setpgid(0, 0);
        tcsetpgrp(0, getpid());
        for (int sig = 1; sig < NSIG; sig++) signal(sig, SIG_DFL);
        if (!cmd_become(u, true)) cmd_die(1, "cannot become %s", u->name);
        if (chdir(u->home)) {
            cmd_err("%s", u->home);
            if (chdir("/")) _exit(1);
            setenv("HOME", "/", 1);
        }
        show_file("motd");
        fflush(stdout);
        cbuf_printf(&name, "-%s", cmd_basename(shell));
        argv[0] = name.s;
        argv[1] = NULL;
        execv(shell, argv);
        cmd_err("%s", shell);
        argv[0] = "-sh";
        execv("/System/Commands/sh", argv);     /* a wrong shell must not lock people out */
        _exit(127);
    }
    setpgid(pid, pid);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    tcsetpgrp(0, getpgrp());
    struct termios t;                           /* drop what was typed ahead */
    if (!tcgetattr(0, &t)) tcsetattr(0, TCSAFLUSH, &t);
    if (tty && !chown(tty, 0, 0)) chmod(tty, 0600);
    exit(0);
}

int main(int argc, char **argv)
{
    int c;
    const char *known = NULL;
    char name[64], password[256];
    struct cmd_user u;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "f:", "")) != -1) known = cmd_optarg;
    if (geteuid()) cmd_diex(1, "only root can do this; use su to change the user");
    if (known) {
        if (getuid()) cmd_diex(1, "only root can use -f");
        if (cmd_user_find(known, &u)) start(&u);
        /* Without accounts the console must still work. */
        if (strcmp(known, "root")) cmd_diex(1, "no user %s", known);
        start(&(struct cmd_user){.name = "root", .home = "/", .shell = "/System/Commands/sh"});
    }
    for (int attempt = 0; attempt < 5; attempt++) {
        if (cmd_optind < argc && !attempt) snprintf(name, sizeof(name), "%s", argv[cmd_optind]);
        else if (!read_name(name, sizeof(name))) return 1;
        if (!name[0]) {
            attempt--;
            continue;
        }
        if (!cmd_read_password("Password: ", password, sizeof(password))) return 1;
        bool good = cmd_user_find(name, &u) && cmd_password_check(name, password);
        explicit_bzero(password, sizeof(password));
        if (good) start(&u);
        /* The same answer for unknown names, and time for no fast guessing. */
        nanosleep(&(struct timespec){.tv_sec = 2}, NULL);
        printf("Login incorrect\n");
    }
    return 1;
}
