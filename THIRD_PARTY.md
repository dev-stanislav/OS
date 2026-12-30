# Third-party components

MiniOS is written from scratch, except for the parts below. Each directory keeps
the licence text of its component; `make lint` checks that nothing is missing here.

| Component | Where | Licence |
|---|---|---|
| [webview2-com 0.39.1](https://github.com/wravery/webview2-rs/tree/edc2caf886175ccaebe86078c9cfe1ae2a187328), [windows 0.62.2](https://github.com/microsoft/windows-rs), serde, serde_json, anyhow, url and tempfile | Optional Windows helper in `tools/rippleview`. Versions pinned by Cargo.lock | MIT or dual MIT/Apache-2.0. Transitive Unicode data and ICU4X crates include Unicode-3.0 notices. |
| [QuickJS 2026-06-04](https://bellard.org/quickjs/quickjs-2026-06-04.tar.xz) | `lib/quickjs/vendor` | MIT, see LICENSE. Core engine only. MiniOS uses its own malloc.h and disables Atomics. Trailing whitespace is trimmed. |
| Lua | `userspace/ports/lua` | MIT |
| Tiny C Compiler | `userspace/ports/tcc` | LGPL 2.1, see COPYING and individual files |
| BearSSL 0.6 | `lib/tls/bearssl` | MIT |
| musl 1.2.4: mathematics (partly from FreeBSD msun), number conversion | `lib/c/math`, parts of `lib/c/stdio/printf.c` and `lib/c/stdlib/floatscan.c` | MIT, BSD-2-Clause and the notices in the files |
| minimp3 (commit 8e80fbd) | `lib/audio/third_party/minimp3` | CC0 1.0 |
| dr_flac 0.13.5 (commit dfbebc3) | `lib/audio/third_party/dr_flac` | public domain or MIT-0 |
| stb_vorbis 1.25 (commit 2186693) | `lib/audio/third_party/stb_vorbis` | public domain or MIT |
| [Noto Sans, Math, Symbols, Symbols 2 and Thai](https://github.com/notofonts/noto-fonts/tree/ffebf8c1ee449e544955a7e813c54f9b73848eac/hinted/ttf) | `assets/dist/Fonts`, fallback faces for web text | SIL Open Font License 1.1, see licenses/Noto-OFL.txt |
| [Noto Sans JP](https://github.com/google/fonts/tree/d50d12f162efc7bde4ce60f64b03949c56c9f317/ofl/notosansjp) | `assets/dist/Fonts/NotoSansJP.ttf` | SIL Open Font License 1.1, see licenses/NotoSansJP-OFL.txt |
| Inter 4.000, subset | `assets/dist/Fonts`, glyphs rendered into the kernel's boot screen | SIL Open Font License 1.1 |
| JetBrains Mono 2.304, subset | `assets/dist/Fonts`, glyphs rendered into the kernel's console font | SIL Open Font License 1.1 |
| Mozilla's root certificates 2.94 | `assets/dist/Certificates` | MPL 2.0 |
| BearSSL 0.6 in the frozen 0.1 kernel | `kernel/third_party/bearssl` | MIT |

The optional Windows process links the Microsoft WebView2 SDK loader via
webview2-com-sys. The [Microsoft WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/)
is supplied by Windows or installed separately. Neither the loader nor the
runtime is part of the guest OS. YouTube is loaded live over HTTPS.

The optional native x86-64 image created by `tools/nativekit.py` takes the
unmodified static [Codex CLI 0.162.1](https://github.com/openai/codex/tree/rust-v0.162.1)
and [ripgrep 15.2.0](https://github.com/BurntSushi/ripgrep/tree/15.2.0)
executables from the OpenAI Linux-musl npm package. The ISO includes the
Apache-2.0 license, upstream Codex notice and ripgrep MIT license under
`/System/Linux/licenses`. These programs are downloaded at build time only
when the user requests this image. No client binaries are stored in Git.

The Linux and dual-boot builds in `tools/livekit.py` use the same Codex inputs,
[Ubuntu 24.04](https://releases.ubuntu.com/noble/) and its Linux kernel,
Xorg, Openbox, NetworkManager, Mesa and supporting packages. Each installed
package retains its notices in `/usr/share/doc`. The media builder uses
Alpine as a temporary build environment, GRUB and xorriso. The desktop
includes the unmodified [Telegram Desktop](https://desktop.telegram.org/)
7.6.0 Linux x86-64 archive ([source](https://github.com/telegramdesktop/tdesktop),
GPL-3.0 with OpenSSL exception). See the matching
[Telegram source tag](https://github.com/telegramdesktop/tdesktop/tree/v7.6.0).

The standalone `linux-iso` target records Ubuntu binary and source package
versions under `/etc/minios/packages.tsv`. Corresponding sources are
available from the [Ubuntu archive](https://launchpad.net/ubuntu/+sources)
and [Ubuntu snapshots](https://snapshot.ubuntu.com/). Steam and its launcher
are excluded from this ISO. The live user can download the official
[Steam launcher](https://repo.steampowered.com/steam/) on first use.
The local dual-boot target includes the launcher from the Steam kit below.
For a local build with `--with-steam-client`, the Valve installer
also supplies the client at build time, including its own subscriber
agreement and third-party notices. Otherwise it updates at first launch.
No client binaries, accounts, game data or generated images are checked in.

The optional local Codex kit is assembled by `tools/codexkit.py`. It downloads
[OpenAI Codex CLI 0.162.1](https://github.com/openai/codex) (Apache-2.0),
the [Alpine Linux 3.25.1](https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/x86_64/)
x86_64 minirootfs and Linux virtual kernel (GPL-2.0), plus
[Git 2.56.1](https://git-scm.com/) (GPL-2.0), [Python](https://www.python.org/),
[TinyCC](https://bellard.org/tcc/), [GNU Make](https://www.gnu.org/software/make/)
and their Alpine dependencies. Package versions and checksums are pinned in
`tools/codexvm/alpine.lock`.
The distribution contains components with separate licenses, including BusyBox,
musl, curl, OpenSSL, PCRE2 and zstd. The [Alpine package index](https://pkgs.alpinelinux.org/)
links to their source and licensing information. The binaries are downloaded
on demand and are not vendored here. Windows desktop clients are installed
separately by the user.

The optional Telegram Desktop kit is assembled locally by `tools/desktopkit.py`.
[Telegram Desktop](https://desktop.telegram.org/) 7.4.4 (GPL-3.0), the Alpine
Linux base, Xvfb, Openbox, TinyCC, Qt, Mesa, libjpeg-turbo and their dependencies
come from [Alpine 3.25](https://dl-cdn.alpinelinux.org/alpine/v3.25/).
The complete package names and digests are in `tools/desktopvm/alpine.lock`.
The [Alpine package catalog](https://pkgs.alpinelinux.org/packages?branch=v3.25)
provides source and license information. The repository contains build
instructions and the MiniOS display adapter, without these package binaries.

The optional Steam installer builds a local image using the
[Ubuntu Base 24.04 archive](https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/),
signed amd64 and i386 packages from [Ubuntu](https://archive.ubuntu.com/ubuntu/),
and the [Valve Steam launcher and libraries](https://repo.steampowered.com/steam/).
The bootstrap kernel and filesystem tools are from Alpine 3.25, listed in
`tools/ubuntuvm/alpine.lock`. The bootstrap inputs have fixed SHA-256 digests.
Ubuntu and Valve package updates are resolved by apt at setup time. Package
license files are installed under `/usr/share/doc` inside the image. The
proprietary Steam client updates itself from Valve on first use. No Steam
client, system image, game or user library is included in the source tree.

The optional persistent home disks for Telegram Desktop and Codex CLI are
formatted by e2fsprogs inside a separate offline Alpine VM. The kernel,
drivers and formatting packages are listed in `tools/ubuntuvm/alpine.lock`.
The installers do not distribute private profiles or application logins.

The optional Wine kit uses the same Ubuntu bootstrap in a separate VM.
It installs [Wine](https://www.winehq.org/) (LGPL-2.1-or-later) with
[32-bit](https://packages.ubuntu.com/noble/wine32) and
[64-bit](https://packages.ubuntu.com/noble/wine64) support from Ubuntu,
plus Xvfb, Openbox, Mesa, FreeType, fonts and the packages listed in
`tools/winevm/packages`. See the installed packages' `/usr/share/doc`
directories for copyright notices. Wine, Windows installers, third-party
games and the user's drives are not distributed with the source.

Bootable images additionally contain GRUB 2 (GPL 3 or later), built and shipped
by the machine which runs `make iso` or `make disk`; its source is available from
<https://www.gnu.org/software/grub/>. GRUB only loads the kernel and is not linked
with it.

Icons, wallpapers, cursors, sounds and the MiniOS logo are original works made for
this project by the scripts in `tools/assets`.
