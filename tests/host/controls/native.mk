# The gallery as a native program for tests/host/controls/scenario.py.
#   make -f tests/host/controls/native.mk        ->  build/host/native/gallery
CT_ROOT := $(patsubst %/tests/host/controls/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
CT_DIR := $(CT_ROOT)/build/host/native
CT_SRC := $(patsubst $(CT_ROOT)/%,%,$(wildcard $(CT_ROOT)/examples/gallery/*.cpp $(CT_ROOT)/lib/gfx/*.c \
  $(CT_ROOT)/lib/base/*.cpp $(CT_ROOT)/lib/archive/*.cpp $(CT_ROOT)/lib/archive/*.c \
  $(CT_ROOT)/lib/minikit/src/*/*.cpp)) tests/host/platform/platform.c $(CT_EXTRA)
CT_FLAGS := -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -isystem $(CT_ROOT)/tests/host/platform/include -isystem $(CT_ROOT)/include -I$(CT_ROOT)/lib/base/include \
  -I$(CT_ROOT)/lib/gfx/include -I$(CT_ROOT)/lib/minikit/include -I$(CT_ROOT)/lib/archive/include
$(CT_DIR)/gallery: $(patsubst %,$(CT_DIR)/gallery-obj/%.o,$(CT_SRC))
	@clang++ -o $@ $^ -lm -lpthread
$(CT_DIR)/gallery-obj/%.c.o: $(CT_ROOT)/%.c
	@mkdir -p $(@D)
	@clang $(CT_FLAGS) -std=gnu11 -MMD -MP -c $< -o $@
$(CT_DIR)/gallery-obj/%.cpp.o: $(CT_ROOT)/%.cpp
	@mkdir -p $(@D)
	@clang++ $(CT_FLAGS) -std=c++20 -fno-exceptions -fno-rtti -MMD -MP -c $< -o $@
-include $(patsubst %,$(CT_DIR)/gallery-obj/%.d,$(CT_SRC))
