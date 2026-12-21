# Feature matrix

The complete goal of the project, by area. Update a row when its state changes.

**State**: `-` not started · `D` designed · `I` implemented · `C` compiles ·
`B` boots · `T` functionally tested · `R` covered by an automated regression
test · `X` blocked. "0.1" tells what the original kernel offered.

## 1. Boot and diagnostics

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Multiboot 1/2, BIOS (GRUB, QEMU -kernel) | yes (PVH note) | D | |
| UEFI boot (x64, ia32) | - | - | GRUB EFI + framebuffer tag |
| i686 PAE, higher half, W^X | - | D | |
| x86_64 long mode | - | D | |
| Boot information, memory map, command line, modules | - | D | |
| Boot logo, splash with real progress, verbose/safe/recovery modes | - | - | never hides a failure |
| Serial log, levels, channels, ring buffer | partial | D | |
| Panic: registers, backtrace with symbols, last log lines, QEMU exit | yes | D | |
| Crash reports for programs | - | - | |
| Boot timing | - | - | |

## 2. Kernel core

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Physical memory: reserved regions, buddy, accounting, tests | - | D | |
| Virtual memory: per-process spaces, RO/NX, guard pages, faults, COW, demand paging, shared memory, mmap files | - | D | |
| Kernel heap: free, realloc, aligned, slabs, canaries, double-free detection | bump only | D | |
| Exceptions, IRQ registration, PIC, APIC/IOAPIC | PIC | D | |
| PIT, TSC, RTC, monotonic and wall clock, sleep, timeouts | PIT, RTC | D | |
| Processes, threads, priorities, preemption, wait/exit codes | table only | D | |
| Synchronisation: spinlock, mutex, semaphore, condition, futex | - | D | |
| User mode, kernel stacks, system call ABI, pointer validation | ping only | D | |
| Signals | - | D | |
| ELF loader: validation, permissions, args, environment | - | D | |
| Pipes, Unix sockets, fd passing, shared memory, events | - | D | |

## 3. Drivers

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Driver model, PCI enumeration, hardware tool | partial | D | |
| Serial, PS/2 keyboard, PS/2 mouse + wheel, VMware/virtio absolute pointer | partial | - | |
| Keyboard layouts (US, UA) and switching | - | - | in the window server and console |
| Bochs VBE mode setting, boot framebuffer (GRUB/UEFI), virtio-gpu | 800x600 | - | |
| ATA PIO/DMA, AHCI, virtio-blk, NVMe | ATA PIO | - | |
| RTL8139, E1000, virtio-net | RTL8139 polled | - | |
| AC'97, Intel HDA | - | - | |
| USB: one tested host controller, HID, mass storage | - | - | xHCI or UHCI/EHCI |
| ACPI tables, power off, restart, power button | - | - | |

## 4. Files

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| VFS: mounts, paths, descriptors, metadata, permissions, symlinks, watches | - | D | |
| MNFS 2: journal, extents, large files, timestamps, ownership | v1, 32x1 KiB | D | |
| mkfs, fsck, image tool, MNFS 1 import | - | D | |
| tmpfs, devfs, init ramdisk | - | D | |
| FAT32 | - | - | |
| MBR and GPT partitions | - | D | |

## 5. Userspace base

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| C library, threads, maths, time zones, DNS | - | - | |
| init and service supervision, clean shutdown | - | - | |
| Shell: history, editing, pipes, redirection, jobs, scripts | built in | - | |
| Commands: help clear pwd ls cd mkdir rmdir touch cat write rm cp mv echo find grep head tail wc sort date uptime uname whoami id ps kill free df du mount umount chmod chown ping ip netstat curl minipkg stat minifetch lspci dmesg | partial | - | only what works |
| Users, groups, password hashing, login, sessions, permissions | names only | - | |
| Pseudo-terminals, ANSI | - | - | |

## 6. Network

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Ethernet, ARP, IPv4, ICMP, UDP, routing, loopback | static, polled | - | |
| TCP with retransmission, many connections | one client | - | |
| DHCP, DNS | fixed | - | |
| Socket API | - | D | |
| TLS (BearSSL) with certificate verification and CA store | 2 anchors | - | |
| HTTP client, downloads | 4 KiB | - | |
| ping, ip, netstat, curl, nslookup | ping | - | |

## 7. Graphics and window system

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Modes 800x600 … 1920x1080, double buffer, damage tracking | 800x600 | - | |
| Antialiased paths, gradients, alpha, blur, images, SIMD | - | - | |
| TrueType text, UTF-8, Ukrainian and English, wrapping, glyph cache | 5x7 capitals | - | Inter, JetBrains Mono (OFL) |
| BMP, PNG, JPEG, GIF | - | - | |
| Window server as a protected process: windows, z-order, focus, move, resize, minimise, maximise, full screen, snap, modal | in kernel | - | |
| Compositor: shadows, rounded corners, translucency, occlusion, animations | - | - | |
| Quality levels, reduced motion/transparency | - | - | |
| Cursor themes, drag and drop, clipboard | - | - | |

## 8. Desktop shell (Luma)

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Design language: light/dark, accent colours, icons, motion | - | - | original design |
| Wallpaper, desktop icons (select, move, open, create, rename, menu, drop) | icons | - | |
| Menu bar: system menu, application menus, clock, network, volume, layout, notifications | - | - | |
| Dock: pinned, running, indicators, minimise, menus, reorder, size, hide, magnification, trash | - | - | |
| Launcher: grid, search, categories, folders, pages, keyboard | - | - | |
| Search (Spotlight-like): apps, files, settings, commands, calculator | - | - | |
| Workspaces, Mission Control | - | - | |
| Control centre, notification centre, focus mode | - | - | |
| Lock and login screens, shutdown UI | - | - | |

## 9. MiniKit

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Lifecycle, windows, events, layout | - | - | |
| Button, label, text field/area, checkbox, radio, switch, slider, progress, list, table, tree, scroll, tabs, toolbar, sidebar, menu, dialog, popover, tooltip, file/colour picker, image, canvas | - | - | |
| Keyboard navigation, themes, accessibility | - | - | |
| Documentation and examples | - | - | |

## 10. Applications

| Application | 0.1 | State | Notes |
|---|---|---|---|
| Files: sidebar, icon/list/column/gallery views, tabs, all operations, quick look, open with, trash | basic | - | |
| Terminal: tabs, scrollback, selection, themes, ANSI | in GUI | - | |
| Settings: all panes, persisted | one toggle | - | |
| Activity Monitor: real accounting, graphs, terminate | - | - | |
| Text Editor: tabs, undo, search/replace, line numbers, autosave, recovery | - | - | |
| Notes | - | - | |
| Calculator: standard, scientific, programmer | text | - | |
| Clock, stopwatch, timer | text | - | |
| Calendar: views, events, reminders | - | - | |
| Image Viewer; Paint | text paint | - | |
| Screenshot: full, window, region | - | - | |
| Media Player (WAV…) | - | - | |
| MiniBrowse: HTML/CSS subset, tabs, bookmarks, history, HTTPS | - | - | |
| App Center: real manifests only | - | - | |
| MiniStudio (editor, build, run) | - | - | |
| Disk Utility, System Information, Archive Manager, Help Viewer | - | - | |
| Games from 0.1: Mines, Free, TBF, Matrix | text | - | |

## 11. System management

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| `.miniapp` bundles, manifest schema, validation | - | - | |
| MiniPkg 2: install/remove/update/search/list, dependencies, hashes, signatures, cache, logs, recovery, path-traversal protection | flags | - | |
| System updates: staging, rollback, log | - | - | |
| Graphical installer: blank virtual disk from the ISO | - | - | explicit confirmation before formatting |
| Recovery environment: fsck, logs, terminal, restore kernel, safe mode | - | - | |

## 12. Quality and distribution

| Feature | 0.1 | State | Notes |
|---|---|---|---|
| Automated QEMU harness: serial, keyboard, mouse, screenshots, timeouts, crash detection | - | T | `tests/harness` |
| Host unit tests with sanitizers | - | T | `tests/host` |
| Acceptance scenario (below) | - | - | |
| Visual regression | - | - | |
| CI: build, tests, analysis, images, artifacts | - | - | |
| SDK: headers, libraries, templates, packaging, samples, documentation | - | - | |
| Builds on Windows MSYS2, Linux, WSL, macOS | MSYS2 | D | |
| Accessibility: contrast, text size, keyboard only, reduced motion | - | - | |
| Languages: English, Ukrainian | - | - | |
| Benchmarks: boot, memory, graphics, files, network | - | - | |

## Acceptance scenario

To be automated end to end: boot → desktop → pointer moves → launcher → file
manager → create a folder → create a text document → open it in the editor →
type → save → read the same file in the terminal → several windows → move and
resize → minimise and restore → change an appearance setting → restart →
document and setting are still there.
