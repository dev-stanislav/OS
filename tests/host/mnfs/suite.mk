KERNEL_SUITES += mnfs
mnfs_SRC := $(addprefix kernel/fs/mnfs/,super.c journal.c alloc.c extent.c inode.c file.c dir.c namei.c mnfs_test.c) \
  kernel/drivers/block/blk.c kernel/drivers/block/cache.c kernel/drivers/block/partition.c \
  tests/host/mnfs/testfs.c tests/host/mnfs/hostcmd.c \
  tests/host/mnfs/basic_test.c tests/host/mnfs/fuzz_test.c tests/host/mnfs/crash_test.c
mnfs_M32 := 1
