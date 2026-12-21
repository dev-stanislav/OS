# Working on MiniOS

Read `docs/ARCHITECTURE.md` first, then `NEXT_TASK.md` for the current state.

## Commands

```sh
make                          # kernel, userspace, init ramdisk (ARCH=i686, MODE=debug)
make ARCH=x86_64              # the 64-bit system
make run                      # boot the persistent disk image in QEMU
make test-host                # native unit tests with ASan/UBSan (fast, run often)
make -C tests/host SUITE=x ARGS="-v prefix"     # one suite, verbose
make test-kernel              # in-kernel tests (KTEST) in QEMU
make test-boot test-gui       # scenarios driven through serial, keyboard, mouse
make V=1                      # show commands
```

Tools: clang, lld, llvm, nasm, python3, QEMU; for `make iso` GRUB and xorriso.
Host tests need the clang sanitizer runtime (`libclang-rt-18-dev`).

## Rules

* **Verify before claiming.** A feature is done when a test (host, KTEST or QEMU)
  proves it. Look at screenshots of anything visual. Report failures as they are.
* **No fakes**: no invented output, statistics, devices or test results, no
  buttons without a backend.
* `include/minios/` is the ABI: append, never renumber; keep structures
  identical on both architectures.
* `kernel/include/kernel/` are contracts between subsystems. Change them only
  together with every user.
* Only standard-library Python in `tools/` and `tests/`; everything must also
  build on MSYS2 UCRT64 (no absolute paths, no case-only name differences, no
  `:` in file names).
* QEMU: always `-display none` with a timeout, only temporary or `images/` disk
  files. Never touch physical disks.
* Commits: Conventional Commits, one finished step per commit, tests run
  before. No force-push, no history rewriting, no generated files or secrets.
* No proprietary code, fonts, icons, sounds or wallpapers. Record third-party
  components in `THIRD_PARTY.md`.

## Debugging

* The serial line has the full kernel log; `tests/out/*.serial.log` after tests.
* `make debug`, then `gdb build/i686-debug/kernel.elf -ex 'target remote :1234'`.
* A panic prints registers and a symbolised backtrace. For user programs use the
  unstripped files in `build/<cfg>/sym/`.
* `-append "ktest=mm"` runs only tests whose names start with `mm`.
