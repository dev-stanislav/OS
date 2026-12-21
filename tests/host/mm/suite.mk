# The parts of the kernel core that need no hardware: the buddy algorithm,
# calendar arithmetic and the ChaCha20 block function.
KERNEL_SUITES += mm
mm_SRC := kernel/mm/buddy.c kernel/mm/buddy_test.c kernel/core/ktm.c kernel/core/ktm_test.c \
  kernel/core/chacha.c kernel/core/chacha_test.c
mm_M32 := 1
