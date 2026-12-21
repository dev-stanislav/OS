# Loop devices with the real VFS below them.
KERNEL_SUITES += loop
loop_SRC = $(VFS_CODE) $(addprefix kernel/drivers/block/,blk.c cache.c partition.c loop.c loop_test.c)
loop_CFLAGS = $(VFS_SHIM_CFLAGS)
loop_M32 := 1
