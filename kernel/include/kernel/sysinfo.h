/* Providers for sysinfo(2).  The subsystem that owns the data registers a
 * function per SYSINFO_* kind from an initcall. */
#pragma once

#include <kernel/types.h>
#include <minios/sysinfo.h>

/* Write as many whole records as fit into the kernel buffer `buf` (NULL when
 * size is 0) and return the bytes needed for all of them, or -errno. */
typedef ssize_t (*sysinfo_fn)(void *buf, size_t size, uintptr_t arg);
int sysinfo_register(int what, sysinfo_fn fn);
