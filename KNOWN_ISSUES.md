# Known issues

## Original 0.1 kernel (`kernel/src`)

Kept only until the new system replaces it:

* No memory protection: every page is writable from user mode, no NULL guard.
* The heap never frees; 12 "processes" are table entries, not programs.
* Multiboot header lies outside the first 8 KiB, so QEMU starts it through the
  PVH note only, and boot information is ignored.
* The filesystem holds 32 nodes of at most 1 KiB and rewrites its whole table on
  every change.
* TLS random seed is weak; only two trust anchors; responses limited to 4 KiB.
* RTL8139 receive ring wrap-around handling is suspicious.

## New kernel

* i686 uses at most 768 MiB of RAM (direct map); use x86_64 for more.
* One CPU only.
