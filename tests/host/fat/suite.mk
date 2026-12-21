KERNEL_SUITES += fat
fat_SRC := $(addprefix kernel/fs/fat/,fat.c table.c names.c dir.c node.c fat_test.c) \
  kernel/drivers/block/blk.c kernel/drivers/block/cache.c kernel/drivers/block/partition.c \
  tests/host/mnfs/testfs.c tests/host/mnfs/hostcmd.c \
  tests/host/fat/ktm.c tests/host/fat/driver_test.c
fat_M32 := 1
