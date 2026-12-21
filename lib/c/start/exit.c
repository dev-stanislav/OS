/* Normal and abnormal termination, atexit() and its C++ relatives. */
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "libc.h"

struct handler {
    void (*fn)(void *);
    void *arg;
    void *dso;
};
/* The first handlers need no allocation, so atexit() cannot fail early. */
static struct handler first[32], *handlers = first;
static size_t count, capacity = countof(first);
static lock_t handler_lock;
static lock_t exit_lock;
static void (*quick[32])(void);
static size_t nquick;

extern void (*const __fini_array_start[])(void) hidden;
extern void (*const __fini_array_end[])(void) hidden;

void *__dso_handle hidden = 0;
int __cxa_atexit(void (*fn)(void *), void *arg, void *dso);
void __cxa_finalize(void *dso);

int __cxa_atexit(void (*fn)(void *), void *arg, void *dso)
{
    int r = 0;
    lock(&handler_lock);
    if (count == capacity) {
        struct handler *bigger = malloc(2 * capacity * sizeof(*bigger));
        if (bigger) {
            memcpy(bigger, handlers, count * sizeof(*bigger));
            if (handlers != first) free(handlers);
            handlers = bigger;
            capacity *= 2;
        } else {
            r = -1;
        }
    }
    if (!r) handlers[count++] = (struct handler){ fn, arg, dso };
    unlock(&handler_lock);
    return r;
}

/* Handlers may register further handlers, which run next. */
void __cxa_finalize(void *dso)
{
    lock(&handler_lock);
    while (count) {
        struct handler h = handlers[--count];
        unlock(&handler_lock);
        h.fn(h.arg);
        lock(&handler_lock);
    }
    unlock(&handler_lock);
    (void)dso;                          /* there is only one: the program */
}

static void call_plain(void *fn) { ((void (*)(void))(uintptr_t)fn)(); }
int atexit(void (*fn)(void)) { return __cxa_atexit(call_plain, (void *)(uintptr_t)fn, 0); }

void exit(int status)
{
    lock(&exit_lock);                   /* only the first caller proceeds */
    __cxa_finalize(0);
    for (size_t n = (size_t)(__fini_array_end - __fini_array_start); n-- > 0;)
        __fini_array_start[n]();
    __stdio_exit();
    _Exit(status);
}

int at_quick_exit(void (*fn)(void))
{
    lock(&handler_lock);
    int r = nquick < countof(quick) ? (quick[nquick++] = fn, 0) : -1;
    unlock(&handler_lock);
    return r;
}

void quick_exit(int status)
{
    while (nquick) quick[--nquick]();
    _Exit(status);
}

void _Exit(int status)
{
    for (;;) SC(SYS_exit_group, status);
}
void _exit(int status) { _Exit(status); }

void abort(void)
{
    raise(SIGABRT);
    /* Handled or ignored: insist. */
    struct sigaction dfl = { .sa_handler = SIG_DFL };
    sigset_t only = (sigset_t)1 << (SIGABRT - 1);
    sigaction(SIGABRT, &dfl, 0);
    sigprocmask(SIG_UNBLOCK, &only, 0);
    raise(SIGABRT);
    _Exit(127);
}

/* For errors that make it unsafe to use stdio or the heap. */
void __fatal(const char *msg)
{
    char line[256];
    size_t n = strlcpy(line, program_invocation_short_name, 64);
    if (n > 63) n = 63;
    line[n] = 0;
    strlcat(line, ": ", sizeof(line));
    strlcat(line, msg, sizeof(line));
    strlcat(line, "\n", sizeof(line));
    SC(SYS_write, 2, line, strlen(line));
    abort();
}
