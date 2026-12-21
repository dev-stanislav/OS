# MiniOS architecture

MiniOS is an independent operating system: its own kernel, drivers, filesystem,
C library, graphics stack, window system and applications. It boots on PC
hardware through Multiboot (QEMU `-kernel`, GRUB on BIOS and UEFI) and exists
for **i686** (PAE) and **x86_64**, built from the same sources.

## 1. Repository layout

| Path | Contents |
|---|---|
| `include/minios/` | **The ABI**: system call numbers, structures and constants shared by the kernel and userspace. Append-only. |
| `kernel/include/kernel/` | Internal kernel interfaces (the contracts between subsystems). |
| `kernel/arch/{i386,x86_64,x86}/` | Boot, paging, traps, context switch; `x86` is shared by both. `<arch/...>` headers. |
| `kernel/core` `mm` `lib` | main, log, scheduler, processes, signals, ELF, futex, system calls; memory; helpers. |
| `kernel/fs` `ipc` `net` | VFS and filesystems; sockets, pipes, shared memory; TCP/IP. |
| `kernel/drivers/` | One directory per class: `block`, `bus`, `input`, `video`, `net`, `audio`, `tty`, `usb`, `power`. |
| `lib/<name>/` | Userspace libraries, each becomes `lib<name>.a`: `c`, `gfx`, `minikit`, `tls`, … Public headers in `lib/<name>/include`. |
| `userspace/bin/` | Command line programs → `/System/Commands`. |
| `services/<name>/` | Daemons and session components → `/System/Services`. |
| `apps/<name>/` | Applications: `app.json`, sources, translations (`uk.lang`) and `resources/`, whose contents go next to the program → `/Applications/<name>.miniapp`. |
| `rootfs/` | `base.manifest` (directories, links, permissions) and static files. |
| `assets/` | Sources of icons, fonts, wallpapers; `assets/dist` → `/System/Library`. |
| `tools/` | Host tools, Python standard library only. |
| `tests/` | `host/` native unit tests, `native/` the desktop compiled for Linux, `harness/` QEMU driver, `test_*.py` scenarios, `user/` programs run inside MiniOS. |
| `kernel/src`, `kernel/boot`, `kernel/Makefile` | The original 0.1 kernel. See *Migration*. |

The root `Makefile` finds sources by wildcard: adding a file needs no build
system change.

## 2. Kernel

### Model

Monolithic, C11, freestanding, no libgcc. **One CPU; the kernel itself is not
preemptible**: a thread in kernel mode runs until it blocks, calls
`schedule()`/`cond_resched()` or returns to user mode. User mode is preempted
by the 250 Hz tick. Consequences:

* Data used only by threads needs a mutex only when it must stay consistent
  *across* a blocking call (`kmalloc` never blocks; block I/O, `copy_*_user`,
  `mutex_lock`, `wait_event*`, `schedule` may).
* Data shared with interrupt handlers needs a spinlock (which disables
  interrupts); never block while holding one.
* Long loops call `cond_resched()`.
* Interrupt handlers do the minimum and defer to `work_queue()` or a thread.

### Boot

`boot.asm` (Multiboot 1 and 2, PVH) builds initial page tables, jumps to the
higher half and calls `kmain()`:

    serial log → boot information → physical memory → heap → traps, IRQs →
    clocks → scheduler → initcalls 0..5 → [ktest] → root filesystem → init

Files register themselves with `INITCALL_*`; there is no central list. A
failing initcall is logged and boot continues. Kernel options (command line):

| Option | Effect |
|---|---|
| `root=/dev/hda2`, `root=auto` | root device; `auto` = first partition holding an MNFS labelled `MiniOS`. Without it the init ramdisk (first Multiboot module) becomes a RAM root ("live"). |
| `init=/path` | first program, default `/System/Services/init` |
| `loglevel=0..4` | verbosity of the screen; the serial line always gets everything |
| `verbose`, `safe`, `recovery` | show the log instead of the splash; minimal drivers and services; recovery environment |
| `ktest[=prefix]`, `panic=exit` | run in-kernel tests; leave QEMU on panic |
| `video=1280x800` | preferred mode |

### Memory

| | i686 | x86_64 |
|---|---|---|
| user | 0x1000 – 0xBFFF0000 | up to 0x7FFF_FFFF_0000 |
| direct map | 0xC0000000, 768 MiB | 0xFFFF8000_00000000, all RAM |
| vmalloc, MMIO, stacks | 0xF0000000 – 0xFF000000 | 0xFFFFC900_00000000 |
| kernel image | 0xC0100000 | 0xFFFFFFFF_80100000 |

Page 0 is never mapped. Kernel text is read-only, everything else is
non-executable (when the CPU has NX). i686 uses PAE so both architectures share
64-bit page table entries and the same walker. Physical pages come from a
buddy allocator (`page_alloc`), small objects from slabs (`kmalloc`), large
virtually contiguous areas from `vmalloc`. Kernel stacks have guard pages.
User mappings are created lazily: anonymous memory, shared objects and files
are filled in by the page-fault handler; `fork` is copy-on-write.

### Processes, threads, signals

A process (`struct process`) owns an address space, descriptor table, working
directory, credentials and signal actions; threads are scheduled. Classes: RT,
NORMAL (least weighted virtual runtime first), IDLE. An exception in user mode
becomes a signal (SIGSEGV, SIGILL, SIGFPE, …) and never stops the kernel; an
exception in kernel mode is a panic with registers, a symbolised backtrace and
the last log lines. The only tolerated kernel fault is inside the user-copy
routines, which return `-EFAULT`.

### System calls

`int 0x80`; numbers in `include/minios/syscall.h`.

| | number | arguments | result |
|---|---|---|---|
| i686 | eax | ebx ecx edx esi edi ebp | eax |
| x86_64 | rax | rdi rsi rdx r10 r8 r9 | rax (rcx, r11 clobbered) |

Results in −4095…−1 are negated `errno` values. 64-bit values travel as
(low, high) pairs on both architectures. Handlers are defined with
`SYSCALLn(name, type, arg, …)`; unimplemented numbers return `-ENOSYS`.
Handlers never dereference user pointers; they use `copy_from_user()` and
friends, and copy structures once before validating them.

### Files

`path → dentry (cached name) → vnode (object) → vnode_ops (driver)`. The VFS
does the path walk, permissions, symlinks, mounts, locking and descriptors;
filesystem drivers only implement `vnode_ops`. Everything that has a
descriptor (files, pipes, sockets, terminals, devices, shared memory, watches)
is a `struct file` with `file_ops`, receives kernel buffers, and supports
`poll`. Drivers publish device nodes with `devfs_register()`.

Native filesystem: **MNFS 2** (`docs/MNFS.md`): 4 KiB blocks, extents, metadata
journal with checksums. The original MNFS 1 images are imported, never
modified. Also: tmpfs, devfs, FAT32.

### Devices

`PCI_DRIVER()` declares a driver with its id table; `probe()` claims a device.
Block drivers register a `block_device`; partitions, the buffer cache and
`/dev` nodes are generic. Input drivers call `input_report()`; the merged
stream is `/dev/input`. Display drivers register an `fb_device`; the highest
priority becomes `/dev/fb0`. Network drivers register a `struct netif`.

## 3. Userspace

* `lib/c`: C library with POSIX-style interfaces over the MiniOS ABI. Programs
  are static ELF executables.
* `lib/gfx`: software rendering: antialiased paths, gradients, blur, TrueType
  text, image formats, SVG icons. No system dependencies, so it is also tested
  natively on the build machine.
* `lib/minikit`: C++20 (no exceptions, no RTTI) application framework.
* Filesystem layout: `/System` (read-only by convention), `/Applications`,
  `/Library` (machine-wide settings, packages, logs), `/Users/<name>`
  (`Desktop`, `Documents`, `Downloads`, `Pictures`, `Music`, `Library`),
  `/Volumes`, `/Temporary`, `/Developer`, `/Recovery`, `/dev`.
  `/bin /etc /tmp /home /apps /system` are compatibility links.
* `/System/Services/init` is process 1: it starts and supervises the services
  listed in `/System/Config/services`, reaps orphans and performs shutdown.

### Graphics session

The **window server** is an ordinary process that owns `/dev/fb0` and
`/dev/input`. Clients connect through a Unix socket, share pixel buffers as
shared memory descriptors, and receive input events. The server composites
windows (shadows, rounded corners, translucency, blur) with damage tracking and
implements moving, resizing, snapping and focus. The desktop shell (menu bar,
dock, launcher, …) is a client with extra privileges.

## 4. Coding rules

* C: gnu11, 4 spaces, about 90 columns, K&R braces, `snake_case`; one-line
  `if` without braces is fine. C++: C++20, same style, `CamelCase` types.
* Comments explain *why*, constraints and protocol; not what the line does.
* Every error path releases what it acquired. Return `-Exxx` from kernel
  functions, `ERR_PTR()` from pointer functions.
* Validate everything that comes from disk, network, ELF files, images or
  userspace: lengths, offsets, integer overflow. Such data must never be able to
  crash the kernel or read out of bounds.
* No placeholder features. Something that does not work is absent, disabled, or
  returns an honest error.
* No third-party code without a compatible licence, recorded in
  `THIRD_PARTY.md`.

## 5. Migration from 0.1

The 0.1 kernel ran everything in ring 0 in a single flat address space with a
bump allocator, a 32-node filesystem and a user interface compiled into the
kernel. Its structure could not be extended to protected processes, so the 0.2
kernel was written next to it under the same `kernel/` directory:

1. `kernel/src` keeps building with `make legacy` until the new system covers
   its commands and applications; the comparison is tracked in
   `docs/FEATURE_MATRIX.md`.
2. Code worth keeping (RTC, PIC handling, Bochs display setup, users, network
   defaults, MiniPkg manifests, games, TLS integration) is ported.
3. Files on an MNFS 1 image (`kernel/minios.img`) are imported by
   `tools/mnfs.py import-v1`; the old image is only read.
4. After parity the old sources are removed; they stay in the git history.
