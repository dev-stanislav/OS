# The window server, in-process and headless, with a small protocol client.
#   make -C tests/host SUITE=windowserver ARGS="-v focus"
HOST_SUITES += windowserver
WS_ROOT := $(patsubst %/tests/host/windowserver/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
ws_rel = $(patsubst $(WS_ROOT)/%,%,$(wildcard $(addprefix $(WS_ROOT)/,$(1))))
WS_SERVER := $(filter-out services/windowserver/main.cpp,$(call ws_rel,services/windowserver/*.cpp))
WS_LIBS := $(call ws_rel,lib/base/*.cpp lib/gfx/*.c) tests/host/platform/platform.c
windowserver_SRC := $(WS_SERVER) $(call ws_rel,tests/host/windowserver/*.cpp) $(WS_LIBS)
# include/ once more as a system directory, after the platform's replacements
# of <minios/...>: that cancels the earlier -I (see tests/host/base/suite.mk).
windowserver_CFLAGS := -isystem $(WS_ROOT)/tests/host/platform/include -isystem $(WS_ROOT)/include \
  -I$(WS_ROOT)/lib/base/include -I$(WS_ROOT)/lib/gfx/include -I$(WS_ROOT)/services/windowserver \
  -Wno-unused-function
