# Uses the file system code and shims of tests/host/vfs (included later).
KERNEL_SUITES += ipc
ipc_SRC = $(VFS_CODE) kernel/ipc/ipc_test.c $(patsubst %,tests/host/%,$(wildcard ipc/*_test.c))
ipc_CFLAGS = $(VFS_SHIM_CFLAGS)
ipc_M32 := 1
