KERNEL_SUITES += usb
usb_SRC := $(addprefix kernel/drivers/usb/,core.c descriptor.c hub.c hid.c hid_report.c \
  usb_test.c hid_test.c) kernel/drivers/input/input.c \
  $(addprefix tests/host/usb/,sim.c glue.c core_test.c hid_device_test.c)
usb_CFLAGS := -I$(ROOT) -include vfs/initcalls.h
usb_M32 := 1
