# MiniOS Native on x86-64

## Booting the Codex image

Build with the usual MiniOS toolchain, Python 3, GRUB rescue tools, mtools
and xorriso. Install both the BIOS and x86-64 UEFI GRUB modules for a dual
firmware image.

```sh
make -j3 ARCH=x86_64 MODE=release native-iso
```

The result is `build/x86_64-release/minios-native.iso`. Select the first
entry, sign in to the live MiniOS desktop with username `user` and password
`user`, then press **Win+R** and type `codex`. **Win+R → codex --projects**
opens the CLI in `$HOME/Projects`. From a terminal use these commands.

```sh
codex --status
codex --version
codex --help
rg --version
codex
```

The launcher calls the ELF at `/System/Linux/bin/codex` directly. The
interactive shortcut uses `--no-daemon`. `codex --dev` starts MiniOS sh.
Explicit CLI arguments stay local. The normal image without these optional
binaries retains the separate PC and Linux-kit launchers.

This live filesystem is in RAM. Files, settings and sign-in state disappear
on power-off. The first boot does not need a network. Actual model use
requires connectivity and a separate Codex sign-in. Loading the account
chooser does not establish end-to-end model requests or sandbox support.

## Build inputs and focused check

The first build downloads the pinned Linux-musl npm package, LICENSE and
NOTICE files to `build/codex-cache`. No npm or node installation is needed.
The package is streamed into a separate tar archive after SHA-256 and length
checks. No home directory, host credentials, VM disk or checkout is packed.
Once cached, the following commands exercise the optional image with the
network and sound output disconnected. QEMU is only the test harness.

```sh
make -j3 ARCH=x86_64 MODE=release kernel native-initrd NATIVE_FLAGS=--offline
python3 tests/native_codex.py
```

The check runs the real CLI and ripgrep in a disposable root, then stops at
the account chooser without signing in. Boot the ISO separately to exercise
the firmware, boot menu and graphical terminal.

## Compatibility boundary

The x86-64 kernel dispatches the Linux `syscall` instruction separately
from MiniOS `int 0x80`. Its loader can run compatible static ELF programs
and static PIEs. Both use the same processes, scheduler, filesystem, memory,
network drivers and PTYs. See [the dispatch table](../kernel/core/linux64.c),
[descriptor-relative paths](../kernel/fs/linux_path.c), [readiness
sets](../kernel/fs/linux_poll.c) and [record locks](../kernel/fs/record.c).

This is a subset of the Linux ABI. It covers the static musl binaries in
this recipe. It does not provide a full Linux distribution, ELF interpreter,
all signal context layouts, nested epoll, namespaces or the complete Linux
sandbox interface. The musl spawn path uses a copy-on-write child and its
exec-status pipe. Writable shared regular-file mappings require coherent
backing pages, currently provided by tmpfs. The kernel reports errors for
unsupported calls. No sandbox or approval setting is relaxed by the launcher.
