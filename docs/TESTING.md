# Testing

| Level | Command | What it does |
|---|---|---|
| Host | `make test-host` | Kernel and library code compiled for the build machine with ASan and UBSan. Blocking code runs on a cooperative scheduler with a virtual clock (`tests/host/kshim.h`). |
| Kernel | `make test-kernel` | Boots with `ktest`; every `KTEST()` runs inside the real kernel. |
| Boot | `make test-boot` | `tests/test_*.py` with `KIND = "boot"`: shell scenarios over the serial line. |
| GUI | `make test-gui` | `KIND = "gui"`: real keyboard and mouse input, screenshots. |

Add `ARCH=x86_64` for the 64-bit system. Results, serial logs and screenshots
are in `tests/out/`.

## Writing tests

* A `KTEST(name)` next to the code it tests (`*_test.c`) runs both natively and
  in the kernel. Register it for the host in `tests/host/<suite>/suite.mk`.
* Pure userspace libraries use `HOST_SUITES` with an ordinary `main()`.
* QEMU scenarios are functions `test_*(context)`; use `context.vm(...)`. Disks are
  opened with `snapshot=on` unless a scenario works on its own copy.
* A test must fail when the feature is broken: check contents and state, not
  only that nothing crashed.

## Panic detection

The harness stops as soon as the serial log contains a panic report. With
`panic=exit` the kernel leaves QEMU through the debug-exit port.
