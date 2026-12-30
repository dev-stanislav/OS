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

## Standalone Linux ISO

On the `minios-linux` branch, use the MiniOS toolchain, Python 3,
QEMU with qemu-img, network access and at least 24 GiB of free build space.

```sh
make -j3 ARCH=x86_64 MODE=release linux-iso
```

The result is `build/x86_64-release/minios-linux.iso`. The build reuses
the shared fonts, icons, account templates and Codex binaries from
`native.tar`. GRUB contains only the Linux desktop, its basic graphics
fallback, restart and power off. It reads `/live/vmlinuz` and `/live/initrd`.
The system mounts `/live/system.squashfs` read-only. The ISO includes
neither the MiniOS kernel nor a guest disk image.

The public image keeps Ubuntu's amd64 and i386 runtime libraries.
The first Steam launch retrieves the official Valve package specified by
`tools/ubuntukit.py`. The launcher checks its size and SHA-256 before
unpacking it into the live user's cache with `dpkg-deb`. No administrative
privileges are needed. The Valve updater then fetches the client. This
requires a network connection and several GiB of available RAM. Do not
combine `--linux-only` with `--with-steam-client`.

Find installed package versions and corresponding source package names in
`/etc/minios/packages.tsv`. See [Using the Linux desktop](#using-the-linux-desktop)
for shortcuts, sign-in and session lifetime.

## Dual-boot desktop ISO

Build the full local image with the following command.

```sh
make -j3 ARCH=x86_64 MODE=release desktop-iso DESKTOP_FLAGS=--with-steam-client
```

The output is `build/x86_64-release/minios-desktop.iso`. Select an entry
from the GRUB menu within eight seconds. The first entry remains the
default. To build a smaller image with only the Steam launcher, omit
`DESKTOP_FLAGS`.

| Entry | Kernel | Programs |
| --- | --- | --- |
| MiniOS | MiniOS x86-64 | MiniOS apps and the static Codex CLI |
| Luma Desktop | Linux x86-64, Ubuntu 24.04 userspace | Luma, Codex CLI, Telegram Desktop, Steam |
| Luma Desktop, basic graphics | Same Linux with `nomodeset` | Fallback for a black screen, limited acceleration |

Both modes run from the boot medium. Neither needs a Windows host,
a running hypervisor or a second computer. Telegram and Steam use the
Linux entry. The MiniOS kernel currently lacks their complete dynamic
linker, Qt, graphics stack and 32-bit runtime.

### Using the Linux desktop

The live user `user` signs in automatically on the first console. Unlock
with `user`. There is no private account on this image. Use a trusted PC.
The medium stays attached. Changes, downloads and account state live in
RAM and disappear on shutdown.

* Select the Codex, Telegram or Steam icon in the Dock. You can also click
  the desktop and use **Win+R** with `codex`, `tg` or `steam`.
* **Win+N** opens NetworkManager's text interface for Wi-Fi and Ethernet.
  **Win+Enter** opens an X terminal. **Alt+Tab** switches X windows.
* Steam uses the Valve launcher and both amd64 and i386 libraries. The
  full build includes the client files. The small build needs an internet
  connection to fetch them and several GiB of free space in the RAM layer
  for the install. Both builds need internet for updates and online play.
  Game compatibility depends on Linux support and hardware drivers.
* The CLI and Telegram require their own sign-in. No PC-side accounts or
  credentials are copied. End the session before leaving the computer.

### Packaging

The build requires network access, the MiniOS toolchain, Python 3,
`qemu-system-x86_64`, `qemu-img` and room for temporary build files.
The disposable Linux build environment runs without display or audio.
It uses a clean `images/steamvm/base.qcow2` as a read-only package
source if available, or prepares a clean system from the Ubuntu recipe.
Build overlays and the compiler stay on the build machine. The ISO
contains kernels, a MiniOS initramfs, a Linux initramfs and a read-only
SquashFS. A tmpfs overlay holds Linux writes. No VM image is loaded at
boot.

Use `DESKTOP_FLAGS="--tcg"` on a build machine without hardware
virtualization. `DESKTOP_FLAGS="--ram 1024"` sets the build VM memory
in MiB. The hardware running the finished image is independent of this
value. The optional build downloads signed distribution packages and
the pinned Telegram tarball. See [third-party components](../THIRD_PARTY.md).

With `--with-steam-client`, an extra temporary Linux boot runs the normal
Valve updater in a new user account with no login details. On reaching the
sign-in window the installer shuts the client down. Packaging attaches the
installer overlay read-only. Only files in the Steam software manifests,
the manifests themselves, the original launcher archive and selected
runtime helpers are copied. The installer user profile, Steam configuration,
games, cookies, logs and account files are excluded. The installed client
build depends on what Valve serves during the build. Use this image locally.
Allow at least 24 GiB of free disk space for the build and network access
to Ubuntu, Telegram and Valve. The guest that runs Valve's updater uses at
least 1536 MiB of memory.
