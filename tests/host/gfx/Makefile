# Extra programs around the libgfx tests (the tests themselves run through
# tests/host/Makefile, see suite.mk):
#
#   make -C tests/host/gfx bench              optimised benchmark, SSE2
#   make -C tests/host/gfx bench-scalar       the same without SSE2
#   make -C tests/host/gfx sheets FONT=...    sample sheets as PNG in $(OUT)
ROOT := $(abspath ../../..)
OUT := $(ROOT)/build/host/gfx-tools
CC := clang
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/gfx -I.
LIB := $(wildcard $(ROOT)/lib/gfx/*.c)
FONT ?= $(ROOT)/assets/dist/Fonts/Inter-Regular.ttf
MONO ?= $(ROOT)/assets/dist/Fonts/JetBrainsMono-Regular.ttf
ARGS ?=

.PHONY: bench bench-scalar sheets
bench: $(OUT)/bench
	cd $(ROOT) && $(OUT)/bench $(ARGS)
bench-scalar: $(OUT)/bench-scalar
	cd $(ROOT) && $(OUT)/bench-scalar $(ARGS)
sheets: $(OUT)/sheet
	$(OUT)/sheet $(OUT) $(FONT) $(MONO)

$(OUT)/bench: bench.c test_font.c $(LIB) $(ROOT)/lib/gfx/internal.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) bench.c test_font.c $(LIB) -o $@ -lm
$(OUT)/bench-scalar: bench.c test_font.c $(LIB) $(ROOT)/lib/gfx/internal.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -DGFX_NO_SIMD bench.c test_font.c $(LIB) -o $@ -lm
$(OUT)/sheet: sheet.c $(LIB) $(ROOT)/lib/gfx/internal.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) sheet.c $(LIB) -o $@ -lm
