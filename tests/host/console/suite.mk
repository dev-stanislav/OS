KERNEL_SUITES += console
console_SRC := $(addprefix kernel/drivers/video/,vt.c vt_test.c draw.c draw_test.c \
  font.c font_data.c splash_data.c)
console_M32 := 1
