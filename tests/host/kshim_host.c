/* The only file of the host test harness that includes C library headers. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

void *host_malloc(size_t size, size_t align)
{
    void *p = NULL;
    if (align < sizeof(void *)) align = sizeof(void *);
    return posix_memalign(&p, align, size ? size : 1) ? NULL : p;
}
void host_free(void *p) { free(p); }
size_t host_usable_size(void *p) { return malloc_usable_size(p); }
void host_write(const char *text, size_t n)
{
    fwrite(text, 1, n, stdout);
    fflush(stdout);
}
void host_exit(int code) { exit(code); }
void host_abort(void) { abort(); }
uint64_t host_clock_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
void host_entropy(void *buf, size_t n)
{
    if (getrandom(buf, n, 0) != (ssize_t)n) abort();
}

/* Tell AddressSanitizer about stack switches. */
void __sanitizer_start_switch_fiber(void **save, const void *bottom, size_t size);
void __sanitizer_finish_switch_fiber(void *save, const void **old_bottom, size_t *old_size);

struct context {
    ucontext_t uc;
    void *stack;
    size_t stack_size;
    void *fake_stack;
    void (*entry)(void *);
    void *arg;
};
static struct context main_context;
static struct context *starting;

static void trampoline(void)
{
    struct context *self = starting;
    __sanitizer_finish_switch_fiber(NULL, NULL, NULL);
    self->entry(self->arg);
    abort();    /* threads never return */
}
void *host_context_new(void (*entry)(void *), void *arg, size_t stack)
{
    struct context *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->stack = malloc(stack);
    c->stack_size = stack;
    c->entry = entry;
    c->arg = arg;
    getcontext(&c->uc);
    c->uc.uc_stack.ss_sp = c->stack;
    c->uc.uc_stack.ss_size = stack;
    c->uc.uc_link = NULL;
    makecontext(&c->uc, trampoline, 0);
    return c;
}
void *host_context_main(void)
{
    pthread_attr_t attr;
    pthread_getattr_np(pthread_self(), &attr);
    pthread_attr_getstack(&attr, &main_context.stack, &main_context.stack_size);
    pthread_attr_destroy(&attr);
    return &main_context;
}
void host_context_switch(void *from_context, void *to_context)
{
    struct context *from = from_context, *to = to_context;
    starting = to;
    __sanitizer_start_switch_fiber(&from->fake_stack, to->stack, to->stack_size);
    swapcontext(&from->uc, &to->uc);
    __sanitizer_finish_switch_fiber(from->fake_stack, NULL, NULL);
}
void host_context_free(void *context)
{
    struct context *c = context;
    if (c == &main_context) return;
    free(c->stack);
    free(c);
}

void *host_file_open(const char *path, bool write)
{
    int fd = open(path, write ? O_RDWR : O_RDONLY);
    return fd < 0 ? NULL : (void *)(intptr_t)(fd + 1);
}
static int fd_of(void *file) { return (int)(intptr_t)file - 1; }
ssize_t host_file_pread(void *file, void *buf, size_t n, uint64_t offset)
{
    return pread(fd_of(file), buf, n, (off_t)offset);
}
ssize_t host_file_pwrite(void *file, const void *buf, size_t n, uint64_t offset)
{
    return pwrite(fd_of(file), buf, n, (off_t)offset);
}
uint64_t host_file_size(void *file)
{
    struct stat st;
    return fstat(fd_of(file), &st) ? 0 : (uint64_t)st.st_size;
}
void host_file_close(void *file) { close(fd_of(file)); }
