# Native programs for tests/harness/luma.py: the window server and the demo
# client, optimised and without sanitizers (the scenarios measure frame times).
#   make -f tests/host/windowserver/native.mk        (from the repository root)
#   ->  build/host/native/windowserver, build/host/native/luma-demo
WS_ROOT := $(patsubst %/tests/host/windowserver/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
ws_rel = $(patsubst $(WS_ROOT)/%,%,$(wildcard $(addprefix $(WS_ROOT)/,$(1))))
WS_SERVER := $(filter-out services/windowserver/main.cpp,$(call ws_rel,services/windowserver/*.cpp))
WS_LIBS := $(call ws_rel,lib/base/*.cpp lib/gfx/*.c) tests/host/platform/platform.c
WS_NATIVE_DIR := $(WS_ROOT)/build/host/native
WS_NATIVE_SRC := services/windowserver/main.cpp $(WS_SERVER) $(WS_LIBS)
WS_DEMO_SRC := tests/host/windowserver/demo/demo.cpp $(WS_LIBS)
WS_NATIVE_FLAGS := -O2 -g -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter \
  -Wno-missing-field-initializers -Wno-unused-function -I$(WS_ROOT)/include \
  -isystem $(WS_ROOT)/tests/host/platform/include -isystem $(WS_ROOT)/include \
  -I$(WS_ROOT)/lib/base/include -I$(WS_ROOT)/lib/gfx/include -I$(WS_ROOT)/services/windowserver
.PHONY: all
all: $(WS_NATIVE_DIR)/windowserver $(WS_NATIVE_DIR)/luma-demo
$(WS_NATIVE_DIR)/windowserver: $(patsubst %,$(WS_NATIVE_DIR)/obj/%.o,$(WS_NATIVE_SRC))
	@clang++ -o $@ $^ -lm -lpthread
$(WS_NATIVE_DIR)/luma-demo: $(patsubst %,$(WS_NATIVE_DIR)/obj/%.o,$(WS_DEMO_SRC))
	@clang++ -o $@ $^ -lm -lpthread
$(WS_NATIVE_DIR)/obj/%.c.o: $(WS_ROOT)/%.c
	@mkdir -p $(@D)
	@clang $(WS_NATIVE_FLAGS) -std=gnu11 -MMD -MP -c $< -o $@
$(WS_NATIVE_DIR)/obj/%.cpp.o: $(WS_ROOT)/%.cpp
	@mkdir -p $(@D)
	@clang++ $(WS_NATIVE_FLAGS) -std=c++20 -fno-exceptions -fno-rtti -MMD -MP -c $< -o $@
-include $(patsubst %,$(WS_NATIVE_DIR)/obj/%.d,$(WS_NATIVE_SRC) $(WS_DEMO_SRC))
