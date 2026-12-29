# The example applications as native programs, for tests/host/minikit/server_test.py
# and for trying things out with tests/harness/luma.py.
#   make -f tests/host/minikit/native.mk        (from the repository root)
#   ->  build/host/native/hello, build/host/native/gallery
MK_ROOT := $(patsubst %/tests/host/minikit/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
mk_rel = $(patsubst $(MK_ROOT)/%,%,$(wildcard $(addprefix $(MK_ROOT)/,$(1))))
MK_DIR := $(MK_ROOT)/build/host/native
MK_LIB := $(call mk_rel,lib/minikit/src/*/*.cpp lib/base/*.cpp lib/gfx/*.c lib/archive/*.c lib/archive/*.cpp) \
  tests/host/platform/platform.c
MK_FLAGS := -O2 -g -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter \
  -Wno-missing-field-initializers -I$(MK_ROOT)/include \
  -isystem $(MK_ROOT)/tests/host/platform/include -isystem $(MK_ROOT)/include \
  -I$(MK_ROOT)/lib/base/include -I$(MK_ROOT)/lib/gfx/include -I$(MK_ROOT)/lib/minikit/include \
  -I$(MK_ROOT)/lib/archive/include
objects = $(patsubst %,$(MK_DIR)/kit/%.o,$(1))
.PHONY: all
all: $(MK_DIR)/hello $(MK_DIR)/gallery
$(MK_DIR)/hello: $(call objects,$(call mk_rel,examples/hello/*.cpp) $(MK_LIB))
	@clang++ -o $@ $^ -lm -lpthread
$(MK_DIR)/gallery: $(call objects,$(call mk_rel,examples/gallery/*.cpp) $(MK_LIB))
	@clang++ -o $@ $^ -lm -lpthread
$(MK_DIR)/kit/%.c.o: $(MK_ROOT)/%.c
	@mkdir -p $(@D)
	@clang $(MK_FLAGS) -std=gnu11 -MMD -MP -c $< -o $@
$(MK_DIR)/kit/%.cpp.o: $(MK_ROOT)/%.cpp
	@mkdir -p $(@D)
	@clang++ $(MK_FLAGS) -std=c++20 -fno-exceptions -fno-rtti -MMD -MP -c $< -o $@
-include $(patsubst %.o,%.d,$(call objects,$(MK_LIB) $(call mk_rel,examples/*/*.cpp)))
