/* Runs real kernel code natively on the build machine.
 *
 * kshim.c + kshim_host.c implement the kernel primitives that filesystem,
 * IPC and network code needs (kmalloc, klog, mutexes, wait queues, timers,
 * work queues, kernel threads, pages, user copies) on top of a cooperative
 * scheduler with a VIRTUAL clock: when every thread sleeps, time jumps to the
 * next deadline.  Blocking code therefore runs deterministically and fast,
 * under AddressSanitizer and UndefinedBehaviorSanitizer.
 *
 * Tests are ordinary KTEST()s, so the same file also runs inside the real
 * kernel.  main() below runs every KTEST linked into the binary; arguments
 * select tests by prefix. */
#pragma once

#include <kernel/sched.h>
#include <kernel/process.h>

/* Called before the first test; the default does nothing. */
void host_setup(void);
/* Run other threads until nobody is runnable or sleeping with a deadline
 * before `ns` from now. */
void host_run_for(u64 ns);
/* Make allocation number n (counting from now) fail; 0 = never. */
void host_fail_alloc_after(unsigned n);
size_t host_live_allocations(void);

/* Services from the real C library (kshim_host.c). */
void *host_malloc(size_t size, size_t align);
void host_free(void *p);
size_t host_usable_size(void *p);
void host_write(const char *text, size_t n);
void host_exit(int code) __noreturn;
void host_abort(void) __noreturn;
u64 host_clock_ns(void);
void host_entropy(void *buf, size_t n);
void *host_context_new(void (*entry)(void *), void *arg, size_t stack);
void *host_context_main(void);
void host_context_switch(void *from, void *to);
void host_context_free(void *context);
/* Files on the build machine, for tools such as host-side fsck. */
void *host_file_open(const char *path, bool write);
ssize_t host_file_pread(void *file, void *buf, size_t n, u64 offset);
ssize_t host_file_pwrite(void *file, const void *buf, size_t n, u64 offset);
u64 host_file_size(void *file);
void host_file_close(void *file);
