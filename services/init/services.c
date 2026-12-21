/* Starting, watching and stopping the services. */
#include "init.h"

#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define STABLE_MS 10000         /* a run this long clears the failure count */
#define STOP_MS 5000            /* from SIGTERM to SIGKILL */
#define WAIT_MS 10000           /* longest wait for `wait=` */
#define WAIT_STEP_MS 100
#define MAX_FAILURES 6

struct service *find_service(const char *name)
{
    for (int i = 0; i < service_count; i++)
        if (!strcmp(services[i].name, name)) return &services[i];
    return NULL;
}

const char *state_name(const struct service *s)
{
    static const char *const names[] = {"stopped", "waiting", "running", "stopping", "failed", "missing"};
    return names[s->state];
}

char *describe_status(char out[64], int status)
{
    const char *name = WIFSIGNALED(status) ? cmd_signal_name(WTERMSIG(status)) : NULL;
    if (WIFSIGNALED(status)) snprintf(out, 64, "ended by signal %s", name ? name : "?");
    else snprintf(out, 64, "exit status %d", WEXITSTATUS(status));
    return out;
}

static void child(const struct service *s, int out)
{
    sigset_t none;
    struct cmd_user user;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    for (int sig = 1; sig < NSIG; sig++) signal(sig, SIG_DFL);
    setsid();
    int in = open(s->tty[0] ? s->tty : "/dev/null", O_RDWR);
    if (in < 0) {
        dprintf(out >= 0 ? out : 2, "cannot open %s: %s\n", s->tty[0] ? s->tty : "/dev/null", strerror(errno));
        _exit(126);
    }
    dup2(in, 0);
    dup2(out >= 0 ? out : in, 1);
    dup2(out >= 0 ? out : in, 2);
    if (in > 2) close(in);
    if (s->tty[0]) {
        /* The terminal may still be in the state a killed editor left. */
        struct termios t;
        ioctl(0, TIOCSCTTY, 0);
        if (!tcgetattr(0, &t)) {
            t.c_iflag |= ICRNL;
            t.c_oflag |= OPOST | ONLCR;
            t.c_lflag |= ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN;
            tcsetattr(0, TCSANOW, &t);
        }
    }
    setenv("TERM", s->tty[0] ? s->term : "dumb", 1);
    if (s->nice) setpriority(PRIO_PROCESS, 0, s->nice);
    if (!cmd_user_find(s->user, &user)) {
        /* Without accounts only root's own services can run. */
        if (strcmp(s->user, "root")) {
            fprintf(stderr, "no user %s\n", s->user);
            _exit(126);
        }
        user = (struct cmd_user){.name = "root", .home = "/", .shell = "/System/Commands/sh"};
    }
    if (!cmd_become(&user, true)) {
        fprintf(stderr, "cannot become %s: %s\n", s->user, strerror(errno));
        _exit(126);
    }
    if (chdir(user.home) && chdir("/")) _exit(126);
    execv(s->argv[0], s->argv);
    fprintf(stderr, "%s: %s\n", s->argv[0], strerror(errno));
    _exit(errno == ENOENT ? 127 : 126);
}

pid_t run_program(const struct service *s, int out)
{
    pid_t pid = fork();
    if (pid == 0) child(s, out);
    return pid;
}

/* Runs the service now, or lets it wait for the path in `wait=`. */
static int expected;                    /* services that run in this mode */

static void launch(struct service *s)
{
    int fds[2] = {-1, -1};
    if (access(s->argv[0], X_OK)) {
        if (s->state != MISSING) log_init("%s: %s does not exist", s->name, s->argv[0]);
        s->state = MISSING;
        return;
    }
    if (s->wait[0] && access(s->wait, F_OK) && now_ms() < s->wait_until) {
        s->state = WAITING;
        s->deadline = now_ms() + WAIT_STEP_MS;
        return;
    }
    if (!s->tty[0] && pipe2(fds, O_CLOEXEC)) fds[0] = fds[1] = -1;
    if (fds[0] >= 0) fcntl(fds[0], F_SETFL, O_NONBLOCK);
    s->started = now_ms();
    s->pid = run_program(s, fds[1]);
    if (fds[1] >= 0) close(fds[1]);
    if (s->pid < 0) {
        log_alert("%s: cannot start: %s", s->name, strerror(errno));
        if (fds[0] >= 0) close(fds[0]);
        s->pid = 0;
        s->state = WAITING;
        s->deadline = now_ms() + 1000;
        return;
    }
    if (s->out >= 0) service_output(s), close(s->out);
    s->out = fds[0];
    s->state = RUNNING;
    s->ran = true;
    log_init("%s started, process %d", s->name, (int)s->pid);
    int running = 0;
    for (int i = 0; i < service_count; i++) running += services[i].state == RUNNING;
    if (expected) boot_screen(60 + 35 * running / (expected > running ? expected : running));
}

void start_service(struct service *s)
{
    s->wanted = true;
    if (s->state == STOPPING) {
        s->again = true;
        return;
    }
    if (s->state == RUNNING) return;
    s->failures = 0;
    s->wait_until = now_ms() + WAIT_MS;
    launch(s);
}

void stop_service(struct service *s)
{
    s->wanted = s->again = false;
    if (s->state == WAITING) s->state = IDLE;
    if (s->state != RUNNING) return;
    /* Every service leads a group of its own (setsid). */
    if (kill(-s->pid, SIGTERM)) kill(s->pid, SIGTERM);
    kill(-s->pid, SIGCONT);
    s->state = STOPPING;
    s->deadline = now_ms() + STOP_MS;
}

void apply_conditions(void)
{
    expected = 0;
    for (int i = 0; i < service_count; i++)
        expected += !services[i].removed && !services[i].manual && conditions_hold(services[i].conditions);
    for (int i = 0; i < service_count; i++) {
        struct service *s = &services[i];
        if (s->removed) {
            if (s->state == RUNNING || s->state == WAITING) stop_service(s);
            continue;
        }
        if (s->manual) continue;
        bool wanted = conditions_hold(s->conditions);
        if (!wanted && s->wanted) stop_service(s);
        else if (wanted && !s->wanted && !(s->policy == RESTART_NEVER && s->ran)) start_service(s);
        else if (wanted && s->state == MISSING) start_service(s);
    }
}

void service_output(struct service *s)
{
    char buf[1024];
    ssize_t n;
    /* A noisy service must not keep init busy: a few reads, then the others. */
    for (int round = 0; round < 8 && s->out >= 0; round++) {
        n = read(s->out, buf, sizeof(buf));
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        if (n <= 0) {
            if (s->line.n) log_line(s->name, s->line.s, s->line.n);
            cbuf_reset(&s->line);
            close(s->out);
            s->out = -1;
            return;
        }
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] != '\n') cbuf_putc(&s->line, buf[i]);
            if (buf[i] == '\n' || s->line.n >= 800) {
                if (s->line.n) log_line(s->name, s->line.s, s->line.n);
                cbuf_reset(&s->line);
            }
        }
    }
}

void service_exited(pid_t pid, int status)
{
    char text[64];
    struct service *s = NULL;
    for (int i = 0; i < service_count; i++) if (services[i].pid == pid) s = &services[i];
    if (!s) return;                             /* an orphan */
    /* What it said last comes before the news of its end. */
    for (int i = 0; i < 16 && s->out >= 0; i++) service_output(s);
    int64_t now = now_ms();
    bool failed = !WIFEXITED(status) || WEXITSTATUS(status), stopping = s->state == STOPPING;
    s->pid = 0;
    s->status = status;
    s->state = IDLE;
    /* Children it left behind go with it. */
    kill(-pid, SIGKILL);
    if (stopping) {
        log_init("%s stopped", s->name);
        if (!s->again) return;
        s->again = false;
        s->wanted = true;
        s->failures = 0;
        s->wait_until = now + WAIT_MS;
        launch(s);
        return;
    }
    if (!failed && s->policy != RESTART_ALWAYS) {
        log_init("%s finished", s->name);
        return;
    }
    if (failed) log_alert("%s: %s", s->name, describe_status(text, status));
    if (s->policy == RESTART_NEVER) {
        s->state = FAILED;
        return;
    }
    /* The end of a login session is normal and gets a new prompt at once. */
    if (now - s->started >= STABLE_MS || (!failed && s->tty[0] && now - s->started >= 1000)) s->failures = 0;
    else s->failures++;
    if (s->failures >= MAX_FAILURES && !s->tty[0]) {
        s->state = FAILED;
        log_alert("%s failed %d times, giving up", s->name, s->failures);
        if (graphical && !strcmp(s->name, "windowserver")) {
            log_alert("no graphics: continuing with a text console");
            graphical = false;
            apply_conditions();
            boot_screen(100);
        }
        return;
    }
    int delay = s->failures ? 100 << (s->failures > 8 ? 8 : s->failures) : 0;
    s->restarts++;
    s->state = WAITING;
    s->deadline = now + delay;
    s->wait_until = s->deadline + WAIT_MS;
}

int64_t run_timers(void)
{
    int64_t now = now_ms(), next = -1;
    for (int i = 0; i < service_count; i++) {
        struct service *s = &services[i];
        if (s->state == STOPPING && now >= s->deadline) {
            log_alert("%s does not stop, killing it", s->name);
            kill(-s->pid, SIGKILL);
            kill(s->pid, SIGKILL);
            s->deadline = now + STOP_MS;
        } else if (s->state == WAITING && now >= s->deadline) {
            launch(s);
        }
        if ((s->state == STOPPING || s->state == WAITING) && (next < 0 || s->deadline < next)) next = s->deadline;
    }
    return next;
}

void reap(void)
{
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) service_exited(pid, status);
}

static void pause_ms(int ms)
{
    struct timespec t = {ms / 1000, ms % 1000 * 1000000L};
    nanosleep(&t, NULL);
}

void stop_everything(void)
{
    /* Later services may depend on earlier ones: go backwards, but do not
     * wait for each one. */
    for (int i = service_count - 1; i >= 0; i--) stop_service(&services[i]);
    for (int64_t end = now_ms() + STOP_MS; now_ms() < end;) {
        bool busy = false;
        reap();
        for (int i = 0; i < service_count; i++) {
            if (services[i].out >= 0) service_output(&services[i]);
            busy = busy || services[i].pid > 0;
        }
        if (!busy) break;
        pause_ms(20);
    }
    for (int i = 0; i < service_count; i++)
        if (services[i].pid > 0) log_alert("%s does not stop, killing it", services[i].name),
                                 kill(-services[i].pid, SIGKILL);
    reap();
    if (getpid() != 1) return;                  /* kill(-1) is only for process 1 */
    kill(-1, SIGTERM);
    kill(-1, SIGCONT);
    for (int i = 0; i < 100 && !(kill(-1, 0) && errno == ESRCH); i++) reap(), pause_ms(20);
    kill(-1, SIGKILL);
    for (int i = 0; i < 50 && !(kill(-1, 0) && errno == ESRCH); i++) reap(), pause_ms(20);
}
