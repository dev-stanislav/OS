/* Program startup: arguments, static TLS, constructors, main(). */
#include <elf.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <unistd.h>
#include "libc.h"

struct __libc __libc;
char **environ;
char *program_invocation_name = (char *)"", *program_invocation_short_name = (char *)"";

extern void (*const __preinit_array_start[])(int, char **, char **) hidden;
extern void (*const __preinit_array_end[])(int, char **, char **) hidden;
extern void (*const __init_array_start[])(int, char **, char **) hidden;
extern void (*const __init_array_end[])(int, char **, char **) hidden;
extern const char __ehdr_start[] hidden;        /* defined by the linker */
int main(int argc, char **argv, char **envp);

/* Most programs fit here, which saves them a system call and a page. */
static char main_tls[sizeof(struct __pthread) + 1024] __attribute__((__aligned__(64)));

static size_t block_align(void)
{
    size_t need = _Alignof(struct __pthread) > 64 ? _Alignof(struct __pthread) : 64;
    return __libc.tls_align > need ? __libc.tls_align : need;
}

size_t __tls_block_size(void)
{
    return ALIGN_UP(__libc.tls_size, block_align()) + sizeof(struct __pthread) +
           block_align();
}

struct __pthread *__tls_setup(void *block, size_t size)
{
    uintptr_t tcb = ((uintptr_t)block + size - sizeof(struct __pthread)) &
                    ~(uintptr_t)(block_align() - 1);
    memcpy((void *)(tcb - __libc.tls_size), __libc.tls_image, __libc.tls_image_size);
    struct __pthread *p = (struct __pthread *)tcb;
    p->self = p;
    return p;
}

static void find_tls_segment(void)
{
#ifdef __LP64__
    typedef Elf64_Ehdr Ehdr;
    typedef Elf64_Phdr Phdr;
#else
    typedef Elf32_Ehdr Ehdr;
    typedef Elf32_Phdr Phdr;
#endif
    const Ehdr *eh = (const Ehdr *)__ehdr_start;
    const Phdr *ph = (const Phdr *)(__ehdr_start + eh->e_phoff);
    __libc.tls_align = 1;
    for (unsigned i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_TLS) continue;
        size_t align = ph[i].p_align ? ph[i].p_align : 1;
        /* Distance from the thread pointer, exactly as the linker computes it
         * for TLS variant II: the image keeps its address modulo p_align. */
        __libc.tls_size = ph[i].p_memsz +
                          ((0 - ph[i].p_vaddr - ph[i].p_memsz) & (align - 1));
        __libc.tls_align = align;
        __libc.tls_image = (const void *)(uintptr_t)ph[i].p_vaddr;
        __libc.tls_image_size = ph[i].p_filesz;
    }
}

__attribute__((__noreturn__)) hidden void __libc_start(long *sp)
{
    int argc = (int)sp[0];
    char **argv = (char **)(sp + 1), **envp = argv + argc + 1, **p = envp;
    while (*p) p++;
    environ = envp;
    __libc.argv = argv;
    __libc.auxv = (size_t *)(p + 1);

    find_tls_segment();
    void *block = main_tls;
    size_t size = sizeof(main_tls);
    if (__tls_block_size() > size) {
        size = ALIGN_UP(__tls_block_size(), PAGE);
        long r = SC(SYS_mmap, 0, size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (is_error(r)) SC(SYS_exit_group, 127);
        block = (void *)r;
    }
    struct __pthread *self = __tls_setup(block, size);
    __libc.nthreads = 1;
    if (is_error(SC(SYS_set_tls, self))) SC(SYS_exit_group, 127);
    self->tid = (int)SC(SYS_gettid);

    if (argc > 0 && argv[0]) {
        const char *slash = strrchr(argv[0], '/');
        program_invocation_name = argv[0];
        program_invocation_short_name = slash ? (char *)slash + 1 : argv[0];
    }
    size_t n = (size_t)(__preinit_array_end - __preinit_array_start);
    for (size_t i = 0; i < n; i++) __preinit_array_start[i](argc, argv, envp);
    n = (size_t)(__init_array_end - __init_array_start);
    for (size_t i = 0; i < n; i++) __init_array_start[i](argc, argv, envp);
    exit(main(argc, argv, environ));
}

int *__errno_location(void) { return &__self()->err; }

unsigned long getauxval(unsigned long type)
{
    for (size_t *a = __libc.auxv; a && a[0] != AT_NULL; a += 2)
        if (a[0] == type) return a[1];
    errno = ENOENT;
    return 0;
}

const char *getprogname(void) { return program_invocation_short_name; }
