# Third-party components

MiniOS is written from scratch, except for the parts below. Each directory keeps
the licence text of its component; `make lint` checks that nothing is missing here.

| Component | Where | Licence |
|---|---|---|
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

Bootable images additionally contain GRUB 2 (GPL 3 or later), built and shipped
by the machine which runs `make iso` or `make disk`; its source is available from
<https://www.gnu.org/software/grub/>. GRUB only loads the kernel and is not linked
with it.

Icons, wallpapers, cursors, sounds and the MiniOS logo are original works made for
this project by the scripts in `tools/assets`.
