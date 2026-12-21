# Next task

Finish milestone 0.2: boot the new kernel to a userspace shell from a
persistent disk, on both architectures.

1. Kernel core: `kernel/arch`, `kernel/core`, `kernel/mm` (contracts in
   `kernel/include/kernel`).
2. VFS, IPC, terminals: `kernel/fs`, `kernel/ipc`, `kernel/drivers/tty`.
3. Storage: `kernel/drivers/block`, `kernel/fs/mnfs`, `tools/mnfs.py`,
   `tools/mkdisk.py`.
4. `lib/c`, `lib/gfx`, `userspace/bin`, `assets`.
5. Integrate, `make run`, write `tests/test_boot.py`.

Then milestone 0.3 (`ROADMAP.md`).
