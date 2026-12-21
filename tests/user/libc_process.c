/* Threads, signals and processes in a whole program; output as in libc_basic.c. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            printf("%s:%d: %s (errno %d)\n", __FILE__, __LINE__, #cond, errno); \
        }                                                                      \
    } while (0)

/* --- Threads ------------------------------------------------------------- */
enum { THREADS = 6, ROUNDS = 4000 };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_key_t key;
static long total, turn, shared[2], prepared;
static atomic_long destroyed, inconsistent;
static __thread long mine = 5;
static sem_t items;
static void prepare(void) { prepared++; }
static void destroy(void *p) { destroyed += p != NULL; }

static void *work(void *arg)
{
    long id = (long)arg;
    pthread_once(&once, prepare);
    if (mine != 5) inconsistent++;
    mine = id;
    pthread_setspecific(key, arg);
    for (int i = 0; i < ROUNDS; i++) {
        pthread_mutex_lock(&lock);
        total++;
        pthread_mutex_unlock(&lock);
        if (i % 16 == 0) {
            pthread_rwlock_wrlock(&rw);
            shared[0]++, shared[1]++;
            pthread_rwlock_unlock(&rw);
        } else if (i % 4 == 0) {
            pthread_rwlock_rdlock(&rw);
            if (shared[0] != shared[1]) inconsistent++;
            pthread_rwlock_unlock(&rw);
        }
        char *p = malloc((size_t)(i * 37 % 3000) + 1);
        p[0] = (char)id;
        if (i % 3) p = realloc(p, (size_t)(i % 500) + 1);
        if (p[0] != (char)id) inconsistent++;
        free(p);
        if (i % 64 == 0) sem_post(&items);
    }
    for (int i = 0; i < 50; i++) {      /* strictly in turn */
        pthread_mutex_lock(&lock);
        while (turn % THREADS != id - 1) pthread_cond_wait(&changed, &lock);
        turn++;
        pthread_cond_broadcast(&changed);
        pthread_mutex_unlock(&lock);
    }
    errno = (int)id;
    sched_yield();
    if (mine != id || errno != id) inconsistent++;
    return (void *)(id * 10);
}
static void *forever(void *arg)
{
    (void)arg;
    for (;;) pause();
}
static void test_threads(void)
{
    pthread_t t[THREADS];
    pthread_attr_t attr;
    CHECK(pthread_key_create(&key, destroy) == 0 && sem_init(&items, 0, 0) == 0);
    CHECK(pthread_attr_init(&attr) == 0 && pthread_attr_setstacksize(&attr, 256 << 10) == 0);
    for (long i = 0; i < THREADS; i++) CHECK(pthread_create(&t[i], i % 2 ? &attr : NULL, work, (void *)(i + 1)) == 0);
    for (int i = 0; i < THREADS * ((ROUNDS + 63) / 64); i++) while (sem_wait(&items)) { }
    for (long i = 0; i < THREADS; i++) {
        void *result = NULL;
        CHECK(pthread_join(t[i], &result) == 0 && result == (void *)((i + 1) * 10));
    }
    CHECK(total == THREADS * ROUNDS && turn == THREADS * 50 && !inconsistent && prepared == 1 && destroyed == THREADS && mine == 5);
    CHECK(sem_trywait(&items) == -1 && errno == EAGAIN);

    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    if ((until.tv_nsec += 30000000) >= 1000000000) until.tv_nsec -= 1000000000, until.tv_sec++;
    pthread_mutex_lock(&lock);
    CHECK(pthread_cond_timedwait(&changed, &lock, &until) == ETIMEDOUT && pthread_mutex_trylock(&lock) == EBUSY);
    pthread_mutex_unlock(&lock);
    pthread_mutexattr_t ma;
    pthread_mutex_t m;
    pthread_mutexattr_init(&ma), pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE), pthread_mutex_init(&m, &ma);
    CHECK(!pthread_mutex_lock(&m) && !pthread_mutex_lock(&m) && !pthread_mutex_unlock(&m) && !pthread_mutex_unlock(&m)
          && pthread_mutex_unlock(&m) == EPERM);
    CHECK(pthread_create(&t[0], NULL, forever, NULL) == 0 && pthread_detach(t[0]) == 0);        /* exit() ends it */
}

/* --- Signals ------------------------------------------------------------- */
static volatile sig_atomic_t caught, info_pid;
static void on_signal(int sig) { caught = caught * 100 + sig; }
static void on_info(int sig, siginfo_t *info, void *context)
{
    (void)context;
    caught = sig, info_pid = info->si_pid;
}
static void test_signals(void)
{
    struct sigaction sa = { .sa_handler = on_signal }, old;
    double before = 1.25;
    CHECK(sigaction(SIGUSR1, &sa, &old) == 0 && old.sa_handler == SIG_DFL && sigaction(SIGUSR2, &sa, NULL) == 0);
    raise(SIGUSR1);
    CHECK(caught == SIGUSR1 && before == 1.25);
    sigset_t block, pending;
    sigemptyset(&block), sigaddset(&block, SIGUSR1);
    caught = 0;
    CHECK(sigprocmask(SIG_BLOCK, &block, NULL) == 0 && !raise(SIGUSR1) && !caught && !sigpending(&pending) && sigismember(&pending, SIGUSR1) == 1);
    CHECK(sigprocmask(SIG_UNBLOCK, &block, NULL) == 0 && caught == SIGUSR1);
    sa = (struct sigaction){ .sa_sigaction = on_info, .sa_flags = SA_SIGINFO };
    CHECK(sigaction(SIGUSR2, &sa, NULL) == 0 && kill(getpid(), SIGUSR2) == 0);
    CHECK(caught == SIGUSR2 && info_pid == getpid());
    /* A timer interrupts a pause. */
    sa = (struct sigaction){ .sa_handler = on_signal };
    sigaction(SIGALRM, &sa, NULL);
    struct itimerval timer = { .it_value = { 0, 30000 } };
    caught = 0;
    CHECK(setitimer(ITIMER_REAL, &timer, NULL) == 0 && pause() == -1 && errno == EINTR && caught == SIGALRM);
    signal(SIGPIPE, SIG_IGN);
    int p[2];
    CHECK(pipe(p) == 0 && !close(p[0]) && write(p[1], "x", 1) == -1 && errno == EPIPE && !close(p[1]));
}

/* --- Processes ----------------------------------------------------------- */
static void test_processes(char *self)
{
    int status, p[2];
    char buf[100];
    pid_t pid = fork();
    if (!pid) _exit(getppid() > 0 ? 7 : 1);
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 7);
    if (!(pid = fork())) for (;;) pause();
    CHECK(waitpid(pid, &status, WNOHANG) == 0 && kill(pid, SIGKILL) == 0 && waitpid(pid, &status, 0) == pid && WIFSIGNALED(status)
          && WTERMSIG(status) == SIGKILL);
    CHECK(waitpid(-1, &status, 0) == -1 && errno == ECHILD);

    /* The buffer of stdio must not be written twice, atexit() must run. */
    CHECK(pipe(p) == 0);
    if (!(pid = fork())) {
        dup2(p[1], 1), close(p[0]), close(p[1]);
        setenv("LIBC_TEST", "passed on", 1);
        execl(self, self, "child", "a b", NULL);
        _exit(127);
    }
    close(p[1]);
    size_t n = 0;
    for (ssize_t r; (r = read(p[0], buf + n, sizeof(buf) - 1 - n)) > 0;) n += (size_t)r;
    buf[n] = 0;
    CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 3 && !strcmp(buf, "a b,passed on;at exit"));
    close(p[0]);

    posix_spawn_file_actions_t fa;
    char *args[] = { self, "child", "spawned", NULL }, *env[] = { "LIBC_TEST=x", NULL };
    CHECK(!posix_spawn_file_actions_init(&fa) && !posix_spawn_file_actions_addopen(&fa, 1, "/tmp/libc-spawn", O_WRONLY | O_CREAT | O_TRUNC, 0600));
    CHECK(posix_spawn(&pid, self, &fa, NULL, args, env) == 0 && waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 3);
    posix_spawn_file_actions_destroy(&fa);
    FILE *f = fopen("/tmp/libc-spawn", "r");
    CHECK(f && fgets(buf, sizeof(buf), f) && !strcmp(buf, "spawned,x;at exit"));
    if (f) fclose(f);
    unlink("/tmp/libc-spawn");
    CHECK(posix_spawn(&pid, "/no/such/program", NULL, NULL, args, env) == ENOENT);

    CHECK(system("exit 5") == 5 << 8 && system(NULL));
    CHECK((f = popen("echo from the shell", "r")) && fgets(buf, sizeof(buf), f) && !strcmp(buf, "from the shell\n") && pclose(f) == 0);

    /* Memory after fork: private copies, and shared mappings. */
    int *common = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(common != MAP_FAILED);
    volatile int own = 1;
    if (common != MAP_FAILED) {
        if (!(pid = fork())) own = 2, *common = 9, _exit(0);
        CHECK(waitpid(pid, &status, 0) == pid && own == 1 && *common == 9 && !munmap(common, 4096));
    }
    struct rlimit limit;
    CHECK(getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur > 10);

    /* Crashes end in the right signal. */
    if (!(pid = fork())) {
        freopen("/dev/null", "w", stderr);
        char *volatile q = malloc(40);
        free(q), free(q);
        _exit(0);
    }
    CHECK(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    if (!(pid = fork())) *(volatile int *)16 = 1, _exit(0);
    CHECK(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);
}
static void at_exit(void) { printf(";at exit"); }

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "child")) {
        atexit(at_exit);
        printf("%s,%s", argv[2], getenv("LIBC_TEST"));
        return 3;
    }
    test_signals();
    test_processes(argv[0]);
    test_threads();
    if (failures) printf("libc_process: %d failures\n", failures);
    else printf("libc_process: ok\n");
    return failures != 0;
}
