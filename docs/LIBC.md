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
* `MINIOS_DNS=a.b.c.d[,e.f.g.h]` sets the name servers that the resolver sees.
* Mounting, most `minios_sysinfo` lists, `fs_watch`, kernel log and reboot are not
  available: these calls fail with `ENOSYS` or `EPERM`.

## Behaviour worth knowing

* **Memory.** `free()` checks the header of every block: a double free, a wild
  pointer or an overwritten header prints a message and aborts.
* **Threads.** A thread that ends wakes `pthread_join()` through the futex the
  kernel clears. There is no `pthread_cancel()` and no `sigaltstack()`.
* **Regular expressions** (`regex/`, our own) match leftmost-longest in time
  proportional to text and pattern. Groups follow the POSIX rule, from left to
  right each part takes the longest text; glibc differs in about 0.5 % of random
  patterns. Only back references need backtracking, which gives up with
  `REG_ESPACE` after five million steps. A pattern may expand to 20,000
  instructions and nest 250 levels deep.
* **Names.** Numbers, `/etc/hosts`, `localhost`, then DNS over UDP to the servers
  of the network interfaces: three rounds of 1.5, 3 and 5 seconds over all
  servers. IPv4 only, no TCP fallback, no cache, no search domains.
* **Passwords.** `crypt()` knows `$pbkdf2-sha256$rounds$salt$hash` (the default,
  60,000 rounds) and `$6$` (SHA-512-crypt). Check them with `crypt_verify()`.
* **Locales.** Numbers, dates and character classes are the same everywhere:
  text is UTF-8. `setlocale()` accepts names such as `uk_UA.UTF-8` and only
  remembers them.
* **Time zones** come from `TZ` or `/Library/Preferences/timezone`: a name from the
  built-in table or a POSIX rule. `lib/c/time/zones.h` is made from the IANA data:
  `python3 lib/c/time/mkzones.py /usr/share/zoneinfo`.

## C++

`include/c++/` and `cxx/` are a compact subset of the C++20 library for
`-fno-exceptions -fno-rtti`: strings and views, `vector`, `array`, `span`,
`optional`, `pair`, `map`/`set` (also multi and unordered), `unique_ptr`,
`shared_ptr`, `weak_ptr`, `function`, `atomic`, algorithms, `<type_traits>`,
`<limits>` and the C headers. Compile with `-nostdinc++` and
`-isystem lib/c/include/c++` in front of `lib/c/include`.

What would throw elsewhere (`at()`, `value()`, `std::stoi()` with bad text, no
memory) prints a message and aborts. `-D_CXX_ASSERTIONS` also checks `operator[]`,
`front()` and the like. Differences from other libraries:

* `std::string` and `std::string_view` are classes for `char`, not templates.
* `std::vector<bool>` is an ordinary vector of bytes with real references.
* Iterators of `vector`, `string`, `array` and `span` are plain pointers.
* Not there: streams, `list`, `deque`, `tuple`, `variant`, `mutex`, `thread`,
  `chrono`, `format`, ranges. Use pthreads and `printf()`.

## Tests

* `make -C tests/host SUITE=libc` compiles the library natively with the address
  and undefined behaviour sanitizers, renames its symbols (`ml_printf`) and
  compares it with glibc on random input; `ARGS="-v regex"` selects tests,
  `ARGS="-x 10"` runs ten times as many cases. `tests/host/libc/cxx/trace.cpp`
  is built with this C++ library and with libstdc++ and has to print the same.
  The suite needs an x86_64 Linux machine.
* `tests/user/libc_*.c` are whole programs. They run in MiniOS from
  `/Developer/Tests/` and on Linux: `tools/linux-run.py tests/user/libc_basic.c`.
