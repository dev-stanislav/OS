# Programming languages: Lua and C

MiniOS contains two languages made by others: the Lua interpreter and the Tiny C
Compiler (TinyCC, "tcc"). Both run inside MiniOS as ordinary static programs, and
tcc makes programs for the system it runs on, without any other computer.

```sh
lua                                     # a conversation; os.exit() or Ctrl+D ends it
lua script.lua argument...
luac -o script.luac script.lua          # check a script, or compile it to bytecode

cc -Wall -o hello hello.c && ./hello    # cc is another name of tcc
cc -o calculator main.c parser.c functions.c
cc -c parser.c                          # object file; tcc -ar rcs libparser.a parser.o
cc -run hello.c argument...             # compile and start at once
#!/System/Commands/tcc -run             # first line of a C file that is a script
```

Programs to start with are in `/Developer/examples/c`; `README.txt` there
describes them.

| Path | Contents |
| --- | --- |
| `userspace/ports/rules.mk` | make rules, included by the root Makefile |
| `userspace/ports/lua` | Lua, unchanged |
| `userspace/ports/tcc` | TinyCC with the changes listed below |
| `userspace/ports/tcc-minios` | our part of the compiler: linker, `-run`, builtins, headers, runtime |
| `userspace/ports/tests` | tests, run on Linux (see below) |
| `sdk/examples/c` | the example programs |

Installed files:

| Path | Contents |
| --- | --- |
| `/System/Commands/{lua,luac,tcc,cc}` | programs; `cc` is a link to `tcc` |
| `/Developer/include` | headers of the C library, `minios/*.h`, and the compiler's own: `float.h iso646.h stdalign.h stdarg.h stdbool.h stddef.h stdint.h stdnoreturn.h` |
| `/Developer/lib/crt0.o`, `libc.a` | start file and C library, the same as for all programs, without debug information |
| `/Developer/lib/libtcc1.a` | our runtime of the compiler |
| `/Developer/lib/{libm.a,libpthread.a}` | empty: `-lm` and `-lpthread` are accepted, the functions are in `libc.a` |
| `/Developer/examples/c` | example programs |
| `/Developer/licenses` | licences of Lua and TinyCC |
| `/Library/Lua/5.4` | not installed; Lua looks there for modules (`?.lua`, `?/init.lua`), then in the current directory |

## Lua

Version 5.4.9 with the complete standard library, on our C library. The sources
are unchanged; everything is set in `rules.mk`: `LUA_USE_POSIX` (`mkstemp`,
`popen`, `sigaction`, `gmtime_r`, `_longjmp`), `LUA_COMPAT_5_3`, the search paths
and `/Temporary` for `os.tmpname`. MiniOS programs are static, so modules written
in C cannot be loaded; `package.loadlib` and `require` say so. The line at the
prompt is edited by the terminal, without a history.

## TinyCC

### Choices

* One compiler, for the machine it runs on: i386 code in the 32-bit system,
  x86_64 in the 64-bit system. `-m32` and `-m64` are errors.
* C11 by default (`-std=c89`, `c99`, `c11`, `gnu…` are accepted), `long double`
  is the 80-bit type of the x87, as in the library.
* Static programs only. `-shared` and libraries that are not `.a` files are
  errors, not ignored.
* `-run` cannot work as in the original, which writes code into memory and jumps
  there: MiniOS has no memory that is writable and executable. The program is
  linked into a private directory in `/Temporary` and started from there; its
  exit status is that of `tcc` (128 + n after signal n), and the file is removed.
  Several source files, `-` (standard input) and `#!` lines work. The original
  keeps the program inside the compiler's process, here it is a child.

### Executables

tcc's own ELF output is meant for dynamic linking and mixes writable and
constant data. `tcc-minios/link.c` replaces it. A program looks exactly like
those that the build system links with lld:

| Segment | Flags | Contents |
| --- | --- | --- |
| `PT_LOAD` | R | ELF header, program headers, `.rodata` |
| `PT_LOAD` | R X | `.text` |
| `PT_LOAD` | R W | `.tdata .tbss .preinit_array .init_array .fini_array .data.rel.ro .got .data .bss` |
| `PT_TLS` | R | `.tdata`, `.tbss` (if there are any) |
| `PT_GNU_STACK` | R W | the stack is not executable |

* `ET_EXEC` at 0x00400000 (`-Wl,-image-base=HEX` moves it), no interpreter, no
  dynamic section, entry point `_start` in `crt0.o`.
* Every `PT_LOAD` starts on its own page of the file and of memory. The kernel
  maps each with its own protection, so nothing is writable and executable and
  constants are really constant. For this the compiler puts string literals,
  `const` objects, `__func__` and its floating-point constants into `.rodata`
  instead of `.data`.
* The ELF header is mapped, `__ehdr_start` points to it: `libc` finds the TLS
  segment through the program headers there.
* Only sections that `_start`, a constructor or a retained section needs are
  written (like `--gc-sections`): "Hello, world!" has about 30 KiB.
* `.symtab` and `.strtab` are for debuggers and backtraces; `-s` omits them.
  `-g` adds stabs line information.

Constructors run in the order of `.preinit_array`, `.init_array.NNNNN` by number,
`.init_array`; `.fini_array` accordingly. The linker defines, if they are used:
`__ehdr_start`, `__executable_start`, `etext`, `edata`, `end`, `_etext`, `__etext`,
`_edata`, `_end`, `__bss_start`, `_GLOBAL_OFFSET_TABLE_`, the bounds
`__{preinit,init,fini}_array_{start,end}`, and `__start_NAME`/`__stop_NAME` for any
section whose name is an identifier.

### What the linker accepts

Object files and archives made by clang, nasm, lld (`-r`) and tcc itself:

| Machine | Relocations |
| --- | --- |
| i386 | `32 PC32 PLT32 16 PC16 8 PC8 GOTPC GOTOFF GOT32 GOT32X TLS_LE TLS_LE_32 TLS_IE TLS_GOTIE` |
| x86_64 | `64 PC64 32 32S PC32 PLT32 16 PC16 8 PC8 GOTPCREL GOTPCRELX REX_GOTPCRELX GOTPC32 GOTOFF64 TPOFF32 TPOFF64 GOTTPOFF` |

Weak symbols (defined and undefined), common symbols, COMDAT groups,
`.data.rel.ro`, thread-local data (local-exec and initial-exec), sections with
`SHF_GNU_RETAIN` and more than 100 sections per file work. Code compiled with
`-fPIC` needs `-ftls-model=initial-exec` if it has thread-local data. References
that do not fit into 32 bits, unknown relocation types, sections that are writable
and executable, and symbols defined twice are errors. Undefined symbols are
reported once each, with the function that needs them.

### Runtime library

`libtcc1.a` is written for MiniOS (`tcc-minios/runtime`), because the original is
under the GPL with an exception and assumes glibc's headers. It contains
`alloca`, the functions behind the builtins that `predefs.c` declares
(`__builtin_bswap32`, `clz`, `ctz`, `popcount`, `isnan`, `fpclassify`, …) and, on
x86_64, `va_arg` for structures and conversions between floating point and
`unsigned long`. The 64-bit arithmetic of i686 is in `libc.a`. The file has the
licence of MiniOS, so programs compiled by tcc carry no obligation from TinyCC.

### Changes in `userspace/ports/tcc`

All are marked with `TCC_TARGET_MINIOS`, except for deleted code and corrections
of plain mistakes.

* `tcc.h`: the compiler never runs its output inside itself (`TCC_IS_NATIVE`), no
  semaphore, bounds checker or backtrace; declarations of our files.
* `tccelf.c`: `.rodata`; the output goes to `minios_output_file()`; the loader
  skips `.debug_*`, accepts references to symbol 0, does not load an archive member
  for a weak undefined symbol; old output files are removed before writing, but not
  devices.
* `tccgen.c`: constants, strings and `const` data go to `.rodata`; thread-local
  variables (`_Thread_local`, `__thread`) in `.tdata` and `.tbss`, with
  `gen_thread_address()` in `i386-gen.c` and `x86_64-gen.c`; `__builtin_nan`; unary
  minus of a constant NaN or infinity; hook for returned structures on x86_64;
  `_Atomic` and `_Complex` are reported by name.
* `tccpp.c`: predefined text from `predefs.c`; `u8""`; `\u` and `\U` take exactly 4
  and 8 digits and produce UTF-8; a missing header is no longer reported "in" the
  file that was included before it.
* `x86_64-gen.c`: structures are passed, returned and read with `va_arg` as the
  System V ABI says. The original gives every structure a single class, which is
  wrong for `struct { double d; long n; }` and float members, and then calls
  between code from clang and tcc fail.
* `libtcc.c`: predefined macros (`__minios__`, `__unix__`, `__ELF__`), library and
  start files, options `-s`, `-std=`, errors instead of silence for what is not
  possible here; errors while loading files give exit status 1.
* `tcc.c`: help and version text, `-run`.
* `tcctools.c`: `tcc -ar` lists common, weak and object symbols in the index, too, and
  refuses names that are too long. `tiny_impdef` (Windows, GPL) is removed.
* `tcctok.h`: tokens for these keywords and the NaN builtins.

## Origin

| | Lua | TinyCC |
| --- | --- | --- |
| Version | 5.4.9 | 0.9.27, git 62c30a4a of 14 August 2020 |
| Licence | MIT | LGPL 2.1 or later; test programs also BSD (picoc) |
| Source package | `lua5.4_5.4.9.orig.tar.gz` | `tcc_0.9.27+git20200814.62c30a4a.orig.tar.bz2` |
| Bytes | 373429 | 708943 |
| SHA-256 | `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` | `d63c113bcdd657f51c8ee197a0b0a24203603313e19a52b5f678d40ab7f5df35` |
| SHA-256 of the `.dsc` | `7f6acdea4edc7ce6bfe3627fa0937770bfcc4e9e26817c977df8590e9bc85292` | `619128aa12aedeb741fe58e8003bea8eb8ff491e5581c1364f079a5d376fb299` |

Both come from the Ubuntu archive, `http://archive.ubuntu.com/ubuntu/pool/universe/l/lua5.4/`
and `…/t/tcc/`; the archives match the checksums in the `.dsc` files. The patches of
the distribution are not applied. The first commit of each directory (`chore(ports):
import …`) has the files as they were, so `git diff d703a79 -- userspace/ports/tcc`
shows every change.

* Lua: `src/`, `README`, and `LICENSE` with the text from the end of `lua.h`.
* TinyCC: the compiler for i386 and x86_64, `COPYING`, `RELICENSING`, `README`,
  `VERSION`, `Changelog`, and `tests/tests2`. Not taken: other machines, Windows, the
  original `libtcc1`, bounds checker, `tests2/46_grep` (its licence is unclear) and
  tests for other machines or shared libraries.

LGPL: whoever passes on MiniOS images passes on the compiler, and must offer its source
with the changes: this repository has it. The licence text is in the image.

## Tests

```sh
python3 userspace/ports/tests/run.py                       # i686 and x86_64, 25 s of CPU time
python3 userspace/ports/tests/run.py --arch x86_64 --filter abi -v
python3 tests/run.py --arch i686 boot --filter toolchain   # inside MiniOS, in QEMU
```

The first runner builds `make ports`, links `lua` and `tcc` with the Linux
personality of the C library (docs/LIBC.md) and runs them, and the programs that
tcc makes, as real MiniOS programs on Linux:

* `headers`, `layouts`: every public header compiles alone and without a warning;
  sizes, offsets and limits are the same as with clang.
* `language`, `features`, `abi`, `thread-local`: the output is the same as from clang;
  functions compiled by clang and tcc call each other and share thread-local
  variables in all four combinations; objects of clang with constructors, weak and
  common data, COMDAT and C++.
* `executable`: the rules of the section above, checked in the files.
* `options`, `errors`: command line, messages and their line numbers.
* `examples`: the programs in `sdk/examples/c`, against expected output.
* `compiles-lua`, `compiles-itself`: Lua compiled by tcc passes the Lua tests; tcc
  compiled by itself compiles itself again to the same bytes.
* `lua`: our tests of the language and the library, also as bytecode. The test suite
  of Lua is not part of its source package.
* `tcc/*`: TinyCC's own regression tests. `34_array_assignment` is skipped as in the
  original, `95_bitfields*` run only on x86_64 and `98`/`99` only on i386.

## Known gaps

* C: no `_Atomic` and no `__atomic_…` or `__sync_…` builtins (use a mutex), no
  `_Complex`, `u""` and `U""` strings, `asm goto`; no C++. `<threads.h>`,
  `<stdatomic.h>`, `<complex.h>`, `<tgmath.h>` and `<uchar.h>` do not exist; the macros
  `__STDC_NO_THREADS__`, `__STDC_NO_ATOMICS__` and `__STDC_NO_COMPLEX__` say so.
* `__builtin_unreachable()` does nothing.
* Local variables with `_Alignas` above 16 (x86_64) or 4 (i686) are not aligned.
  Global ones are.
* The compiler stops at the first error of a file and optimises almost nothing.
* `-g` writes stabs, not DWARF. `-b` and `-bt` do not exist.
* On i686 floating-point arithmetic uses the x87 with its extra precision, while
  programs from clang use SSE2; `FLT_EVAL_METHOD` is 2, as the standard demands.
* `tcc -ar` creates archives, it does not list or unpack them.
* Files without an extension are compiled as C.
* No shared libraries, for C or Lua.
