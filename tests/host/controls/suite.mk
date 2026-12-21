# The text model alone, without graphics.
HOST_SUITES += textmodel
textmodel_SRC := lib/minikit/src/text/unicode.cpp lib/minikit/src/text/document.cpp \
  tests/host/controls/textmodel_test.cpp
textmodel_CFLAGS := -I$(ROOT)/lib/gfx/include -I$(ROOT)/lib/minikit/include -fno-exceptions -fno-rtti
