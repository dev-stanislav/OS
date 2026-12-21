KERNEL_SUITES += vfs
VFS_CODE := $(patsubst ../../%,%,$(filter-out %_test.c,$(wildcard ../../kernel/fs/*.c ../../kernel/ipc/*.c \
  ../../kernel/drivers/tty/*.c))) tests/host/vfs/shim_vfs.c
VFS_SHIM_CFLAGS := -include vfs/initcalls.h -Ivfs
vfs_SRC := $(VFS_CODE) $(patsubst ../../%,%,$(wildcard ../../kernel/fs/*_test.c)) $(patsubst %,tests/host/%,$(wildcard vfs/*_test.c))
vfs_CFLAGS := $(VFS_SHIM_CFLAGS)
vfs_M32 := 1
