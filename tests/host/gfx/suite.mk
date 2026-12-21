# libgfx: the library itself is the code under test, built with sanitizers.
# gfx_scalar is the same suite with the SSE2 paths compiled out.
gfx_LIB := $(patsubst $(ROOT)/%,%,$(sort $(wildcard $(ROOT)/lib/gfx/*.c)))
gfx_TESTS := $(patsubst $(ROOT)/%,%,$(sort $(wildcard $(ROOT)/tests/host/gfx/test_*.c)))

HOST_SUITES += gfx gfx_scalar
gfx_SRC := $(gfx_LIB) $(gfx_TESTS)
gfx_CFLAGS := -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/gfx -Wstrict-prototypes
gfx_scalar_SRC := $(gfx_SRC)
gfx_scalar_CFLAGS := $(gfx_CFLAGS) -DGFX_NO_SIMD
