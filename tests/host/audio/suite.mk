KERNEL_SUITES += audio
audio_SRC := $(addprefix kernel/drivers/audio/,audio.c mixer.c audio_test.c) tests/host/audio/glue.c
audio_CFLAGS := -I$(ROOT)
audio_M32 := 1
