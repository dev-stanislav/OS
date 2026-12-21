#pragma once

#include <kernel/types.h>

struct arch_thread {
    uintptr_t sp;               /* saved kernel stack pointer */
    uintptr_t tls_base;         /* user %gs base */
    void *fpu;                  /* 512-byte FXSAVE area, 16-byte aligned */
};

/* User and interrupted kernel registers, as pushed by isr.asm. */
struct trapframe {
    u32 gs, fs, es, ds;
    u32 edi, esi, ebp, __esp, ebx, edx, ecx, eax;
    u32 vector, error;
    u32 eip, cs, eflags;
    u32 esp, ss;                /* only valid when coming from ring 3 */
};
#define TF_IP(tf) ((tf)->eip)
#define TF_SP(tf) ((tf)->esp)
#define TF_BP(tf) ((tf)->ebp)
#define TF_RET(tf) ((tf)->eax)
#define TF_FROM_USER(tf) (((tf)->cs & 3) == 3)
