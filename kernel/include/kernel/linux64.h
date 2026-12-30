/* x86-64 Linux userspace on the native MiniOS scheduler. */
#pragma once
#include <kernel/types.h>

struct trapframe;
long linux64_syscall(struct trapframe *tf);
long linux64_clone(unsigned long flags, uintptr_t sp, int __user *ptid, int __user *ctid,
                   uintptr_t tls);
long linux64_sigaction(int sig, uintptr_t action, uintptr_t old, size_t size);
#define LINUX_AT_FDCWD (-100)
long linux64_at(unsigned op, int fd, uintptr_t name, uintptr_t c, uintptr_t d, const char *exe);
long linux64_futex(u32 __user *addr, unsigned op, u32 value, uintptr_t time,
                   u32 __user *dest, u32 bits);
long linux64_record_lock(int fd, unsigned cmd, void __user *user);
struct file;
void linux64_unwatch(struct file *f);
long linux64_eventfd(unsigned initial, unsigned flags);
long linux64_epoll_create(unsigned flags);
long linux64_epoll_ctl(int epfd, int op, int fd, void __user *event);
long linux64_epoll_wait(int epfd, void __user *events, int max, int timeout);
