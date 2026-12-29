# The core of MiniKit in windows without a server, drawn by the real libraries.
# Pictures: tests/out/minikit/*.png
HOST_SUITES += minikit
minikit_SRC := $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/gfx/*.c $(ROOT)/lib/base/*.cpp \
  $(ROOT)/lib/archive/*.cpp $(ROOT)/lib/archive/*.c \
  $(ROOT)/lib/minikit/src/*.cpp $(ROOT)/lib/minikit/src/*/*.cpp $(ROOT)/tests/host/minikit/*.cpp)) \
  examples/hello/guestbook.cpp tests/host/platform/platform.c
minikit_CFLAGS := -isystem $(ROOT)/tests/host/platform/include -isystem $(ROOT)/include \
  -I$(ROOT)/lib/base/include -I$(ROOT)/lib/archive/include -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/minikit/include \
  -I$(ROOT)/lib/minikit/src -I$(ROOT)/tests/host/controls
