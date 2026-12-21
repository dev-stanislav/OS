KERNEL_SUITES += block
block_SRC := kernel/drivers/block/blk.c kernel/drivers/block/cache.c \
  kernel/drivers/block/partition.c kernel/drivers/block/ramdisk.c \
  kernel/drivers/block/blk_test.c tests/host/block/devfs_test.c
block_M32 := 1
