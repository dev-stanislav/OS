KERNEL_SUITES += usb
usb_SRC := $(addprefix kernel/drivers/usb/,core.c descriptor.c hub.c usb_test.c) \
  $(addprefix tests/host/usb/,sim.c core_test.c)
usb_CFLAGS := -I$(ROOT) -include vfs/initcalls.h
usb_M32 := 1
