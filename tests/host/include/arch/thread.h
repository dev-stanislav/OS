#pragma once
#include <kernel/types.h>
struct arch_thread { void *context; };
struct trapframe { uintptr_t ip, sp, bp, ret; };
