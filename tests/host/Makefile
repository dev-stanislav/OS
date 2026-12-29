# Unit tests that run natively on the build machine.
#
#   make -C tests/host                run everything
#   make -C tests/host SUITE=mnfs     one suite
#   make -C tests/host SUITE=mnfs ARGS="-v mnfs_rename"
#
# A suite is described by tests/host/<name>/suite.mk:
#   KERNEL_SUITES += name     kernel code on top of kshim.c (KTEST tests)
#   HOST_SUITES += name       ordinary programs with their own main()
#   name_SRC := ...           sources relative to the repository root
#   name_CFLAGS := ...        optional extra flags
#   name_ARGS := ...          optional arguments
#   name_M32 := 1             also build and run as a 32-bit program
# Absolute make targets split at spaces in checkout names on Windows.
ROOT := ../..
OUT_FROM_ROOT := build/host
OUT := $(ROOT)/$(OUT_FROM_ROOT)
CC := clang
CXX := clang++
SUITE ?=
ARGS ?=

KERNEL_SUITES :=
HOST_SUITES :=
include $(sort $(wildcard */suite.mk))

SAN := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
  -fno-sanitize-recover=undefined -fno-sanitize=alignment
COMMON := $(SAN) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I$(ROOT)/include
KFLAGS := $(COMMON) -std=gnu11 -Iinclude -I. -I$(ROOT)/kernel/include \
  -DKTEST_SECTION='"ktest_section"' -DCONFIG_DEBUG=1 -fno-builtin -fwrapv -fno-strict-aliasing
KSHIM := tests/host/kshim.c tests/host/kshim_host.c kernel/lib/util.c

SUITES := $(if $(SUITE),$(SUITE),$(KERNEL_SUITES) $(HOST_SUITES))
.PHONY: all $(SUITES)
all: $(SUITES)

# $(1) suite, $(2) object directory suffix, $(3) machine flag
define KERNEL_RULE
$(OUT)/$(1)$(2)/test: $$(patsubst %,$(OUT)/$(1)$(2)/%.o,$$($(1)_SRC) $(KSHIM))
	@clang $(3) $(SAN) -o $$@ $$^
$(OUT)/$(1)$(2)/%.c.o: $(ROOT)/%.c
	@mkdir -p $$(@D)
	@$(CC) $(3) $(KFLAGS) $$($(1)_CFLAGS) -MMD -MP -c $$< -o $$@
$(OUT)/$(1)$(2)/tests/host/kshim_host.c.o: $(ROOT)/tests/host/kshim_host.c
	@mkdir -p $$(@D)
	@$(CC) $(3) $(SAN) -Wall -c $$< -o $$@
-include $$(patsubst %,$(OUT)/$(1)$(2)/%.d,$$($(1)_SRC) $(KSHIM))
endef
define HOST_RULE
$(OUT)/$(1)/test: $$(patsubst %,$(OUT)/$(1)/%.o,$$($(1)_SRC))
	@clang++ $(SAN) -o $$@ $$^ -lm -lpthread
$(OUT)/$(1)/%.c.o: $(ROOT)/%.c
	@mkdir -p $$(@D)
	@$(CC) $(COMMON) -std=gnu11 $$($(1)_CFLAGS) -MMD -MP -c $$< -o $$@
$(OUT)/$(1)/%.cpp.o: $(ROOT)/%.cpp
	@mkdir -p $$(@D)
	@$(CXX) $(COMMON) -std=c++20 $$($(1)_CFLAGS) -MMD -MP -c $$< -o $$@
-include $$(patsubst %,$(OUT)/$(1)/%.d,$$($(1)_SRC))
endef
$(foreach s,$(KERNEL_SUITES),$(eval $(call KERNEL_RULE,$(s),,)))
$(foreach s,$(KERNEL_SUITES),$(if $($(s)_M32),$(eval $(call KERNEL_RULE,$(s),-m32,-m32))))
$(foreach s,$(HOST_SUITES),$(eval $(call HOST_RULE,$(s))))

define RUN
$(1): $(OUT)/$(1)/test $(if $($(1)_M32),$(OUT)/$(1)-m32/test)
	@echo "== $(1)"
	@cd $(ROOT) && UBSAN_OPTIONS=print_stacktrace=1 ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0 \
	  $(OUT_FROM_ROOT)/$(1)/test $$($(1)_ARGS) $(ARGS)
	$(if $($(1)_M32),@echo "== $(1) (32-bit)"; cd $(ROOT) && ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0 $(OUT_FROM_ROOT)/$(1)-m32/test $$($(1)_ARGS) $(ARGS))
endef
$(foreach s,$(KERNEL_SUITES) $(HOST_SUITES),$(eval $(call RUN,$(s))))
