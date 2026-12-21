# The C library

`lib/c` is the C library of MiniOS: one static archive, `libc.a`, and the start
file `crt0`. It covers ISO C11 and the parts of POSIX that programs use, on top
of the system calls in `include/minios/`.

| Directory | Contents |
| --- | --- |
| `include/` | public headers, clean for C and C++ |
| `include/c++/` | small header-only C++ library (see below) |
| `internal/` | declarations shared inside the library |
| `arch/<arch>/` | `crt0`, system call entry, `setjmp`, compiler support |
| `start/` | program start and exit, environment, TLS |
| `sys/` | system calls: files, processes, signals, sockets, terminals |
| `malloc/` | allocator (TLSF with a small cache per thread) |
| `thread/` | pthreads and semaphores on futexes |
| `stdio/`, `stdlib/`, `string/`, `time/`, `regex/`, `user/`, `net/` | as named |
| `math/` | from musl/FreeBSD msun, see `COPYRIGHT.musl` |
| `cxx/` | C++ runtime |

`stdarg.h`, `stdbool.h`, `stddef.h`, `stdint.h`, `stdalign.h`, `stdatomic.h`,
`float.h` and `limits.h` limits come from the compiler.

## Running programs on Linux

`tools/linux-run.py` compiles a program for MiniOS, links it with the MiniOS C
library and runs it directly on an x86_64 Linux machine, without QEMU:

```sh
tools/linux-run.py hello.c -- arg1 arg2            # i686
tools/linux-run.py --arch x86_64 hello.c
tools/linux-run.py --build /tmp/out a.c b.c        # only build, /tmp/out/a
gdb /tmp/out/a                                     # works as usual
```

The library enters the kernel only through `__syscall()`. The script links
`tests/host/libc/linux/personality.c` in front of `libc.a`; its `__syscall()`
translates MiniOS calls and structures to Linux ones (i386 and x86_64).

* `/System/Commands` means `/bin` and `/Temporary` means `/tmp`; other paths are
  those of the Linux machine.
* `MINIOS_DNS=a.b.c.d` sets the name server that the resolver sees.
* Mounting, `minios_sysinfo` lists, `fs_watch`, kernel log and reboot are not
  available: these calls fail with `ENOSYS` or `EPERM`.
