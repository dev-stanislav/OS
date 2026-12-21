#pragma once

#include <kernel/types.h>

struct arch_thread {
    uintptr_t sp;               /* saved kernel stack pointer */
    uintptr_t tls_base;         /* user FS base */
    void *fpu;                  /* 512-byte FXSAVE area, 16-byte aligned */
};

/* User and interrupted kernel registers, as pushed by isr.asm. */
struct trapframe {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rdi, rsi, rbp, rbx, rdx, rcx, rax;
    u64 vector, error;
    u64 rip, cs, rflags, rsp, ss;
};
#define TF_IP(tf) ((tf)->rip)
#define TF_SP(tf) ((tf)->rsp)
#define TF_BP(tf) ((tf)->rbp)
#define TF_RET(tf) ((tf)->rax)
#define TF_FROM_USER(tf) (((tf)->cs & 3) == 3)
