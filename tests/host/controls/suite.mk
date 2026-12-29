# The text model alone, without graphics.
HOST_SUITES += textmodel
textmodel_SRC := lib/minikit/src/text/unicode.cpp lib/minikit/src/text/document.cpp \
  tests/host/controls/textmodel_test.cpp
textmodel_CFLAGS := -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/minikit/include -fno-exceptions -fno-rtti

# Views and controls in windows without a server, drawn by the real libraries.
# Pictures of the gallery: make -C tests/host SUITE=controls ARGS="pictures"
HOST_SUITES += controls
controls_SRC := $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/gfx/*.c $(ROOT)/lib/base/*.cpp \
  $(ROOT)/lib/archive/*.cpp $(ROOT)/lib/archive/*.c \
  $(ROOT)/lib/minikit/src/*.cpp $(ROOT)/lib/minikit/src/*/*.cpp)) tests/host/platform/platform.c \
  examples/gallery/pages.cpp $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/tests/host/controls/ui_*.cpp))
controls_CFLAGS := -isystem $(ROOT)/tests/host/platform/include -isystem $(ROOT)/include \
  -I$(ROOT)/lib/base/include -I$(ROOT)/lib/archive/include -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/minikit/include \
  -I$(ROOT)/lib/minikit/src -I$(ROOT)/examples/gallery
