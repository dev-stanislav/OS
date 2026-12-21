#ifndef _SYS_SYSMACROS_H
#define _SYS_SYSMACROS_H

/* dev_t as built by the kernel: major in the bits above the low 20. */
#define major(d) ((unsigned)((unsigned long long)(d) >> 20))
#define minor(d) ((unsigned)((d) & 0xfffff))
#define makedev(a, b) (((unsigned long long)(a) << 20) | ((b) & 0xfffff))

#endif
