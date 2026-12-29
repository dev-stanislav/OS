HOST_SUITES += wincompat
wincompat_SRC := tests/host/wincompat/main.cpp $(patsubst ../../%,%,$(wildcard ../../lib/wincompat/*.cpp))
wincompat_CFLAGS := -I$(ROOT)/lib/wincompat/include -I$(ROOT)/lib/wincompat
wincompat_ARGS := build/host/wincompat/examples
wincompat_IMAGES := $(patsubst ../../examples/windows/%.c,$(OUT)/wincompat/examples/%.exe,$(wildcard ../../examples/windows/*.c))
$(OUT)/wincompat/test: | $(wincompat_IMAGES)
$(OUT)/wincompat/examples/%.exe: ../../examples/windows/%.c ../../examples/windows/win.h ../../tools/winexamples.py
	@python3 ../../tools/winexamples.py $@
