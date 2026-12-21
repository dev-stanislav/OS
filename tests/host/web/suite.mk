# lib/web: HTML/CSS engine.  One program; `ARGS="-v prefix"` selects tests.
HOST_SUITES += web
web_SRC := $(patsubst $(ROOT)/%,%,$(sort $(wildcard $(ROOT)/lib/web/src/*.cpp $(ROOT)/tests/host/web/*.cpp \
  $(ROOT)/lib/gfx/*.c)))
web_CFLAGS := -I$(ROOT)/lib/web/include -I$(ROOT)/lib/web/src -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/gfx
