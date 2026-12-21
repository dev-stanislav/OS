# Uses the file system code and shims of tests/host/vfs (included later).
KERNEL_SUITES += tty
tty_SRC = $(VFS_CODE) kernel/drivers/tty/tty_test.c $(patsubst %,tests/host/%,$(wildcard tty/*_test.c))
tty_CFLAGS = $(VFS_SHIM_CFLAGS)
tty_M32 := 1
