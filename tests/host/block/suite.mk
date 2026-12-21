KERNEL_SUITES += block
block_SRC := kernel/drivers/block/blk.c kernel/drivers/block/cache.c \
  kernel/drivers/block/partition.c kernel/drivers/block/ramdisk.c \
  kernel/drivers/block/blk_test.c tests/host/block/devfs_test.c
block_M32 := 1

# ata_test.c includes the driver, so that it can replace the port I/O.
KERNEL_SUITES += ata
ata_SRC := tests/host/block/ata_test.c $(addprefix kernel/drivers/block/,blk.c cache.c partition.c)
ata_M32 := 1
