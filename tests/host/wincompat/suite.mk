HOST_SUITES += wincompat
wincompat_SRC := tests/host/wincompat/main.cpp tests/host/wincompat/graphics.cpp
wincompat_SRC += tests/host/wincompat/games.cpp
wincompat_SRC += $(patsubst ../../%,%,$(wildcard ../../lib/wincompat/*.cpp))
wincompat_CFLAGS := -I$(ROOT)/lib/wincompat/include -I$(ROOT)/lib/wincompat
wincompat_ARGS := build/host/wincompat/examples
wincompat_IMAGES := $(patsubst ../../examples/windows/%.c,$(OUT)/wincompat/examples/%.exe,$(wildcard ../../examples/windows/*.c))
$(OUT)/wincompat/test: | $(wincompat_IMAGES)
$(OUT)/wincompat/test: | $(OUT)/wincompat/examples/ArcadeSetup.exe
arcade_SRC := ../../examples/windows/win.h $(wildcard ../../examples/windows/games/*) ../../tools/arcade.py
$(OUT)/wincompat/examples/ArcadeSetup.exe: $(arcade_SRC) ../../tools/winexamples.py
	@python3 -B ../../tools/arcade.py $@
$(OUT)/wincompat/examples/%.exe: ../../examples/windows/%.c ../../examples/windows/win.h ../../tools/winexamples.py
	@python3 ../../tools/winexamples.py $@

# Optionally exercise unmodified MinGW startup code (e.g. WINCOMPAT_CC=gcc
# on MSYS2 UCRT64 or WINCOMPAT_CC=x86_64-w64-mingw32-gcc on Linux).
ifneq ($(WINCOMPAT_CC),)
WINCOMPAT_RC ?= $(patsubst %gcc,%windres,$(WINCOMPAT_CC))
wincompat_ARGS += --mingw
$(OUT)/wincompat/test: | $(OUT)/wincompat/examples/standard.exe $(OUT)/wincompat/examples/standard-gui.exe
$(OUT)/wincompat/test: | $(OUT)/wincompat/examples/Packing.exe
$(OUT)/wincompat/test: | $(OUT)/wincompat/examples/Display.exe
$(OUT)/wincompat/examples/Display.exe: wincompat/display.c
	@mkdir -p $(@D)
	@$(WINCOMPAT_CC) -O2 -s -mwindows $< -o $@ -lddraw -ldxguid -lgdi32
$(OUT)/wincompat/packing.res.o: wincompat/packing.rc
	@mkdir -p $(@D)
	@$(WINCOMPAT_RC) -O coff -i $< -o $@
$(OUT)/wincompat/examples/Packing.exe: wincompat/packing.c $(OUT)/wincompat/packing.res.o
	@mkdir -p $(@D)
	@$(WINCOMPAT_CC) -O2 -s -mwindows $^ -o $@
$(OUT)/wincompat/examples/standard.exe: wincompat/standard.c
	@mkdir -p $(@D)
	@$(WINCOMPAT_CC) -O2 -s $< -o $@
$(OUT)/wincompat/examples/standard-gui.exe: wincompat/standard.c
	@mkdir -p $(@D)
	@$(WINCOMPAT_CC) -O2 -s -mwindows -DGUI $< -o $@
endif
