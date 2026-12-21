/* Child processes, job control, signals and traps. */
#include "sh.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

struct proc {
    pid_t pid;
    int status;                 /* from waitpid */
    enum { RUNNING, STOPPED, DONE } state;
};
struct job {
    struct job *next;
    int id;
    unsigned order;             /* larger = more recently used: %+ */
    pid_t pgid;                 /* 0 without job control */
    struct proc *procs;
    int count;
    char *text;
    bool listed;                /* background or stopped: visible in `jobs` */
    bool reported;              /* the user knows the current state */
    bool saved_modes;
    struct termios modes;       /* of a stopped full-screen program */
};
static struct job *jobs;
static unsigned order;
static int tty = -1;            /* descriptor of the terminal, with job control */
static pid_t shell_pgid;
static struct termios shell_modes;

void jobs_enable(bool on)
{
    if (on == sh.monitor) return;
    if (!on) {
        sh.monitor = false;
        return;
    }
    tty = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (tty < 0 && isatty(2)) tty = fcntl(2, F_DUPFD_CLOEXEC, 10);
    if (tty >= 0 && tty < 10) {
        int high = fcntl(tty, F_DUPFD_CLOEXEC, 10);
        if (high >= 0) {
            close(tty);
            tty = high;
        }
    }
    if (tty < 0) return;
    /* Started in the background: wait until somebody gives us the terminal. */
    pid_t owner;
    while ((owner = tcgetpgrp(tty)) >= 0 && owner != (shell_pgid = getpgrp())) kill(-shell_pgid, SIGTTIN);
    if (owner < 0) {
        sh_error("no job control on this terminal");
        close(tty);
        tty = -1;
        return;
    }
    signal(SIGTTOU, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    if (getsid(0) != getpid()) setpgid(0, 0);
    shell_pgid = getpgrp();
    tcsetpgrp(tty, shell_pgid);
    tcgetattr(tty, &shell_modes);
    sh.monitor = true;
}

void jobs_init(void)
{
    sh.pid = getpid();
}

struct job *job_new(const char *text)
{
    struct job *j = cmd_alloc(sizeof(*j)), **p = &jobs;
    j->text = cmd_strdup(text ? text : "");
    while (*p) p = &(*p)->next;
    *p = j;
    return j;
}

static void job_free(struct job *j)
{
    struct job **p = &jobs;
    while (*p && *p != j) p = &(*p)->next;
    if (*p) *p = j->next;
    free(j->procs);
    free(j->text);
    free(j);
}

pid_t job_fork(struct job *j, bool foreground)
{
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) return pid;
    if (j && sh.monitor) {
        /* Both sides do this: whoever runs first, the group exists in time. */
        pid_t child = pid ? pid : getpid();
        if (!j->pgid) j->pgid = child;
        setpgid(child, j->pgid);
        if (foreground && tty >= 0) tcsetpgrp(tty, j->pgid);
    }
    if (pid && j) {
        j->procs = cmd_realloc(j->procs, (j->count + 1) * sizeof(*j->procs));
        j->procs[j->count++] = (struct proc){.pid = pid, .state = RUNNING};
    }
    return pid;
}

static int job_state(const struct job *j)
{
    int state = DONE;
    for (int i = 0; i < j->count; i++) {
        if (j->procs[i].state == RUNNING) return RUNNING;
        if (j->procs[i].state == STOPPED) state = STOPPED;
    }
    return state;
}

static int code_of(int status)
{
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSTOPPED(status)) return 128 + WSTOPSIG(status);
    return 128 + WTERMSIG(status);
}

static int job_code(const struct job *j)
{
    if (!j->count) return 0;
    int code = code_of(j->procs[j->count - 1].status);
    if (sh.pipefail)
        for (int i = j->count - 1; !code && i >= 0; i--) code = code_of(j->procs[i].status);
    return code;
}

static void record(pid_t pid, int status)
{
    for (struct job *j = jobs; j; j = j->next)
        for (int i = 0; i < j->count; i++)
            if (j->procs[i].pid == pid && j->procs[i].state != DONE) {
                if (WIFCONTINUED(status)) {
                    j->procs[i].state = RUNNING;
                } else {
                    j->procs[i].state = WIFSTOPPED(status) ? STOPPED : DONE;
                    j->procs[i].status = status;
                }
                j->reported = false;
                return;
            }
}

/* Collects state changes; blocks for at least one if asked. */
static bool reap(bool block)
{
    int status;
    pid_t pid = waitpid(-1, &status, WUNTRACED | WCONTINUED | (block ? 0 : WNOHANG));
    if (pid <= 0) return false;
    do record(pid, status);
    while ((pid = waitpid(-1, &status, WUNTRACED | WCONTINUED | WNOHANG)) > 0);
    return true;
}

static void report_signal(const struct job *j)
{
    int status = j->count ? j->procs[j->count - 1].status : 0;
    if (!WIFSIGNALED(status)) return;
    int sig = WTERMSIG(status);
    if (sig == SIGINT) {
        if (sh.monitor && tty >= 0) fputc('\n', stderr);
    } else if (sig != SIGPIPE) {
        fprintf(stderr, "%s\n", strsignal(sig));
    }
}

static struct job *listed_job(struct job *j)
{
    if (!j->listed) {
        int id = 0;
        for (struct job *k = jobs; k; k = k->next)
            if (k->listed && k->id > id) id = k->id;
        j->id = id + 1;
        j->listed = true;
    }
    j->order = ++order;
    return j;
}

static void print_job(struct job *j, bool pids)
{
    static const char *const names[] = {"Running", "Stopped", "Done"};
    struct job *current = NULL, *previous = NULL;
    for (struct job *k = jobs; k; k = k->next) {
        if (!k->listed) continue;
        if (!current || k->order > current->order) previous = current, current = k;
        else if (!previous || k->order > previous->order) previous = k;
    }
    char state[48];
    int s = job_state(j), status = j->count ? j->procs[j->count - 1].status : 0;
    snprintf(state, sizeof(state), "%s", names[s]);
    if (s == DONE && WIFSIGNALED(status)) snprintf(state, sizeof(state), "%s", strsignal(WTERMSIG(status)));
    else if (s == DONE && WEXITSTATUS(status)) snprintf(state, sizeof(state), "Exit %d", WEXITSTATUS(status));
    printf("[%d]%c ", j->id, j == current ? '+' : j == previous ? '-' : ' ');
    if (pids) printf("%d ", (int)(j->pgid ? j->pgid : j->count ? j->procs[0].pid : 0));
    printf("%-10s %s\n", state, j->text);
    j->reported = true;
}

int job_wait(struct job *j)
{
    while (job_state(j) == RUNNING) {
        if (!reap(true) && errno != EINTR) break;       /* ECHILD: lost it */
    }
    int code = job_code(j), state = job_state(j);
    int last = j->count ? j->procs[j->count - 1].status : 0;
    if (sh.monitor && tty >= 0) {
        tcsetpgrp(tty, shell_pgid);
        if (state == STOPPED) j->saved_modes = !tcgetattr(tty, &j->modes);
        /* Programs that were stopped or killed leave the terminal as it was;
         * others may change it on purpose (stty). */
        if (state == STOPPED || WIFSIGNALED(last)) tcsetattr(tty, TCSADRAIN, &shell_modes);
        else tcgetattr(tty, &shell_modes);
    }
    if (state == STOPPED) {
        for (int i = 0; i < j->count; i++)
            if (j->procs[i].state == STOPPED) code = code_of(j->procs[i].status);
        listed_job(j);
        fputc('\n', stderr);
        print_job(j, false);
        fflush(stdout);
        if (sh.loops) sh.unwind = UW_ABORT;
    } else {
        report_signal(j);
        if (sh.interactive && WIFSIGNALED(last) && WTERMSIG(last) == SIGINT) sh.interrupted = 1;
        job_free(j);
    }
    return code;
}

void job_background(struct job *j)
{
    listed_job(j);
    j->reported = true;
    sh.last_bg = j->procs[j->count - 1].pid;
    if (sh.interactive && !sh.subshell) fprintf(stderr, "[%d] %d\n", j->id, (int)sh.last_bg);
    /* A script that never waits must not collect entries without limit. */
    int done = 0;
    reap(false);
    for (struct job *k = jobs; k; k = k->next) done += k->listed && job_state(k) == DONE;
    for (struct job *k = jobs, *next; k && done > 256; k = next) {
        next = k->next;
        if (k != j && k->listed && job_state(k) == DONE) job_free(k), done--;
    }
}

void jobs_notify(void)
{
    reap(false);
    for (struct job *j = jobs, *next; j; j = next) {
        next = j->next;
        if (!j->listed || j->reported) continue;
        if (job_state(j) != RUNNING) print_job(j, false);
        if (job_state(j) == DONE) job_free(j);
    }
    fflush(stdout);
}

void jobs_forget(void)
{
    /* Other processes' children cannot be waited for. */
    while (jobs) job_free(jobs);
    sh.monitor = false;
}

int jobs_stopped(void)
{
    int n = 0;
    reap(false);
    for (struct job *j = jobs; j; j = j->next) n += j->listed && job_state(j) == STOPPED;
    return n;
}

int wait_pid(pid_t pid)
{
    int status = 0;
    pid_t got;
    while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {}
    return got == pid ? code_of(status) : 127;
}

/* "%1", "%+", "%-", "%name", or NULL for the current job. */
static struct job *job_find(const char *spec)
{
    struct job *best = NULL, *second = NULL;
    if (spec && *spec == '%') spec++;
    if (spec && *spec >= '0' && *spec <= '9') {
        for (struct job *j = jobs; j; j = j->next)
            if (j->listed && j->id == atoi(spec)) return j;
        return NULL;
    }
    for (struct job *j = jobs; j; j = j->next) {
        if (!j->listed) continue;
        if (spec && *spec && !strchr("+%-", *spec)) {
            if (!strncmp(j->text, spec, strlen(spec))) return j;
            continue;
        }
        if (!best || j->order > best->order) second = best, best = j;
        else if (!second || j->order > second->order) second = j;
    }
    return spec && *spec == '-' ? second : best;
}

int builtin_jobs(int argc, char **argv)
{
    bool pids = argc > 1 && !strcmp(argv[1], "-l"), only = argc > 1 && !strcmp(argv[1], "-p");
    reap(false);
    for (struct job *j = jobs, *next; j; j = next) {
        next = j->next;
        if (!j->listed) continue;
        if (only) {
            printf("%d\n", (int)(j->pgid ? j->pgid : j->procs[0].pid));
            continue;
        }
        print_job(j, pids);
        if (job_state(j) == DONE && sh.interactive) job_free(j);
    }
    return 0;
}

static int resume(int argc, char **argv, bool foreground)
{
    if (!sh.monitor) return sh_error("%s: no job control", argv[0]), 1;
    struct job *j = job_find(argc > 1 ? argv[1] : NULL);
    if (!j || job_state(j) == DONE) {
        sh_error("%s: %s: no such job", argv[0], argc > 1 ? argv[1] : "current");
        return 1;
    }
    if (foreground) {
        printf("%s\n", j->text);
        fflush(stdout);
        tcsetpgrp(tty, j->pgid);
        if (j->saved_modes) tcsetattr(tty, TCSADRAIN, &j->modes);
        j->saved_modes = false;
    } else {
        listed_job(j);
        printf("[%d] %s\n", j->id, j->text);
    }
    for (int i = 0; i < j->count; i++)
        if (j->procs[i].state == STOPPED) j->procs[i].state = RUNNING;
    j->reported = true;
    if (kill(-j->pgid, SIGCONT)) sh_error("%s: %s", argv[0], strerror(errno));
    return foreground ? job_wait(j) : 0;
}

int builtin_fg(int argc, char **argv) { return resume(argc, argv, true); }
int builtin_bg(int argc, char **argv) { return resume(argc, argv, false); }

/* Waits until `j` (or, if NULL, every background job) is done.  Returns false
 * when a signal with a trap arrived. */
static bool wait_done(struct job *j)
{
    for (;;) {
        bool running = false;
        reap(false);
        for (struct job *k = jobs; k; k = k->next)
            if (k->listed && (!j || j == k) && job_state(k) == RUNNING) running = true;
        if (!running) return true;
        if (sh.pending || sh.interrupted) return false;
        errno = 0;
        if (!reap(true) && errno == ECHILD) return true;
    }
}

int builtin_wait(int argc, char **argv)
{
    int code = 0;
    if (argc < 2) {
        if (!wait_done(NULL)) return 128 + (sh.interrupted ? SIGINT : sh.pending);
        for (struct job *j = jobs, *next; j; j = next) {
            next = j->next;
            if (j->listed && job_state(j) == DONE) job_free(j);
        }
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        struct job *j = NULL;
        long long pid = 0;
        if (argv[i][0] == '%') j = job_find(argv[i]);
        else if (!cmd_number(argv[i], 1, 0x7fffffff, &pid)) {
            sh_error("wait: %s: not a process or job", argv[i]);
            code = 2;
            continue;
        }
        for (struct job *k = jobs; k && pid; k = k->next)
            for (int n = 0; n < k->count; n++)
                if (k->procs[n].pid == pid) j = k;
        if (!j) {
            code = 127;
            continue;
        }
        if (!wait_done(j)) return 128 + (sh.interrupted ? SIGINT : sh.pending);
        code = job_code(j);
        if (job_state(j) == DONE) job_free(j);
    }
    return code;
}

int builtin_kill(int argc, char **argv)
{
    int sig = SIGTERM, i = 1, code = 0;
    if (i < argc && !strcmp(argv[i], "-l")) {
        if (++i < argc) {
            long long n;
            if (cmd_number(argv[i], 0, 255, &n)) {
                const char *name = cmd_signal_name(n > 128 ? (int)n - 128 : (int)n);
                if (!name) return sh_error("kill: %s: unknown signal", argv[i]), 1;
                puts(name);
            } else {
                int s = cmd_signal_number(argv[i]);
                if (s < 0) return sh_error("kill: %s: unknown signal", argv[i]), 1;
                printf("%d\n", s);
            }
            return 0;
        }
        for (int s = 1; s < 64; s++)
            if (cmd_signal_name(s)) printf("%2d %s\n", s, cmd_signal_name(s));
        return 0;
    }
    if (i < argc && argv[i][0] == '-' && argv[i][1] && strcmp(argv[i], "--")) {
        const char *name = argv[i] + 1;
        if (!strcmp(name, "s") || !strcmp(name, "n")) name = ++i < argc ? argv[i] : "?";
        sig = cmd_signal_number(name);
        if (sig < 0) return sh_error("kill: %s: unknown signal", name), 2;
        i++;
    }
    if (i < argc && !strcmp(argv[i], "--")) i++;
    if (i >= argc) return sh_error("usage: kill [-signal] pid|%%job ..."), 2;
    for (; i < argc; i++) {
        long long pid;
        if (argv[i][0] == '%') {
            struct job *j = job_find(argv[i]);
            if (!j) {
                sh_error("kill: %s: no such job", argv[i]);
                code = 1;
                continue;
            }
            bool failed = false;
            if (j->pgid) failed = kill(-j->pgid, sig) != 0;
            else for (int n = 0; n < j->count; n++) failed |= j->procs[n].state != DONE && kill(j->procs[n].pid, sig);
            /* A stopped job only sees SIGTERM when it continues. */
            if (!failed && job_state(j) == STOPPED && (sig == SIGTERM || sig == SIGHUP) && j->pgid)
                kill(-j->pgid, SIGCONT);
            if (failed) sh_error("kill: %s: %s", argv[i], strerror(errno)), code = 1;
        } else if (!cmd_number(argv[i], -0x7fffffff, 0x7fffffff, &pid)) {
            sh_error("kill: %s: not a process or job", argv[i]);
            code = 1;
        } else if (kill((pid_t)pid, sig)) {
            sh_error("kill: %s: %s", argv[i], strerror(errno));
            code = 1;
        }
    }
    return code;
}

/* --- signals ------------------------------------------------------------------------------- */
static char *traps[65];         /* [0] = EXIT; NULL default, "" ignore */
static volatile sig_atomic_t arrived[65];
static bool ignored_at_start[65];
volatile sig_atomic_t line_resized;

static void on_signal(int sig)
{
    if (sig == SIGWINCH) line_resized = 1;
    if (sig == SIGINT && sh.interactive && !traps[SIGINT]) {
        sh.interrupted = 1;
        return;
    }
    if (sig > 0 && sig < 65 && traps[sig]) {
        arrived[sig] = 1;
        sh.pending = sig;
    }
}

static void install(int sig, void (*handler)(int))
{
    /* No SA_RESTART: `wait` and the line editor must notice signals. */
    struct sigaction sa = {0};
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, NULL);
}

static void set_signal(int sig)
{
    if (sig <= 0 || sig > 64 || sig == SIGKILL || sig == SIGSTOP) return;
    if (traps[sig]) install(sig, traps[sig][0] ? on_signal : SIG_IGN);
    else if (sh.interactive && !sh.subshell && (sig == SIGINT || sig == SIGWINCH)) install(sig, on_signal);
    else if (sh.interactive && !sh.subshell && (sig == SIGTERM || sig == SIGQUIT)) install(sig, SIG_IGN);
    else if (sh.monitor && !sh.subshell && (sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU)) install(sig, SIG_IGN);
    else install(sig, ignored_at_start[sig] ? SIG_IGN : SIG_DFL);
}

static const int touched[] = {SIGINT, SIGQUIT, SIGTERM, SIGTSTP, SIGTTIN, SIGTTOU, SIGWINCH};

void signals_init(void)
{
    static const int all[] = {SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGALRM, SIGTERM, SIGUSR1, SIGUSR2,
                              SIGTSTP, SIGTTIN, SIGTTOU};
    for (size_t i = 0; i < CMD_COUNT(all); i++) {
        struct sigaction old;
        if (!sigaction(all[i], NULL, &old)) ignored_at_start[all[i]] = old.sa_handler == SIG_IGN;
    }
    for (size_t i = 0; i < CMD_COUNT(touched); i++) set_signal(touched[i]);
}

void signals_for_child(void)
{
    /* Trapped signals fall back to the default, ignored ones stay ignored. */
    bool ignored[65];
    for (int s = 1; s < 65; s++) ignored[s] = ignored_at_start[s] || (traps[s] && !traps[s][0]);
    for (size_t i = 0; i < CMD_COUNT(touched); i++) install(touched[i], ignored[touched[i]] ? SIG_IGN : SIG_DFL);
    for (int s = 1; s < 65; s++)
        if (traps[s] && traps[s][0] && s != SIGKILL && s != SIGSTOP) install(s, SIG_DFL);
}

void signals_subshell(void)
{
    for (int s = 0; s < 65; s++) {
        arrived[s] = 0;
        if (!traps[s] || !traps[s][0]) continue;
        free(traps[s]);
        traps[s] = NULL;
        set_signal(s);
    }
    sh.pending = 0;
    for (size_t i = 0; i < CMD_COUNT(touched); i++) set_signal(touched[i]);
}

bool traps_active(void)
{
    for (int s = 0; s < 65; s++)
        if (traps[s] && traps[s][0]) return true;
    return false;
}

void traps_run(void)
{
    static bool busy;
    if (busy) return;
    busy = true;
    while (sh.pending) {
        sh.pending = 0;
        for (int s = 1; s < 65; s++) {
            if (!arrived[s]) continue;
            arrived[s] = 0;
            if (!traps[s] || !traps[s][0]) continue;
            char *text = cmd_strdup(traps[s]);          /* it may reset itself */
            int status = sh.status;
            run_text(text, strlen(text));
            if (sh.unwind != UW_EXIT) sh.status = status;
            free(text);
        }
    }
    busy = false;
}

void trap_exit(void)
{
    char *text = traps[0];
    traps[0] = NULL;
    if (text && *text) {
        int status = sh.status;
        sh.unwind = UW_NONE;
        run_text(text, strlen(text));
        if (sh.unwind != UW_EXIT) sh.status = status;
    }
    free(text);
}

static int trap_number(const char *name)
{
    if (!strcmp(name, "EXIT")) return 0;
    return cmd_signal_number(name);
}

int builtin_trap(int argc, char **argv)
{
    int i = 1, code = 0;
    if (i < argc && !strcmp(argv[i], "--")) i++;
    if (i >= argc) {
        for (int s = 0; s < 65; s++) {
            if (!traps[s]) continue;
            fputs("trap -- ", stdout);
            print_quoted(traps[s]);
            const char *name = s ? cmd_signal_name(s) : "EXIT";
            if (name) printf(" %s\n", name);
            else printf(" %d\n", s);
        }
        return 0;
    }
    long long ignored;
    const char *action = argv[i];
    /* "trap INT" and "trap 2 3" reset, like "trap - INT". */
    bool reset = !strcmp(action, "-") || cmd_number(action, 0, 64, &ignored) || i + 1 == argc;
    if (!reset || !strcmp(action, "-")) i++;
    for (; i < argc; i++) {
        int s = trap_number(argv[i]);
        if (s < 0) {
            sh_error("trap: %s: unknown signal", argv[i]);
            code = 1;
            continue;
        }
        if (ignored_at_start[s] && !sh.interactive) continue;
        free(traps[s]);
        traps[s] = reset ? NULL : cmd_strdup(action);
        set_signal(s);
    }
    return code;
}
