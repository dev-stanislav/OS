# Development status

**Milestone:** 0.2 — new protected kernel, storage, userspace base.
**Branch:** `claude/trusting-gates-wq8dj8`

| Subsystem | State |
|---|---|
| ABI and kernel interface headers | written, compile for both architectures |
| Build system, host test harness, QEMU harness | working |
| Kernel library (strings, printf, checksums, 64-bit division) | tested natively (64 and 32 bit) |
| Everything else of 0.2 | in progress, see `docs/FEATURE_MATRIX.md` |

**Last bootable system:** the original 0.1 kernel (`make legacy`), boots to its
shell and to Luma in QEMU.
**Last known-good revision:** `cef381b` (0.1).

## Test results

| Date | Suite | Result |
|---|---|---|
| 2026-12-21 | `make test-host` | 8 passed (64-bit), 8 passed (32-bit) |
| 2026-12-21 | 0.1 kernel, manual QEMU boot | shell, `write`/`cat`, Luma file manager work |
