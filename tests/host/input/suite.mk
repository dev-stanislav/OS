KERNEL_SUITES += input
input_SRC := $(addprefix kernel/drivers/input/,input.c ps2.c keymap.c input_test.c \
  keymap_test.c) tests/host/input/glue.c
input_CFLAGS := -I$(ROOT)
input_M32 := 1
