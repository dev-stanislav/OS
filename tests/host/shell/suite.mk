# The command line of MiniOS on the build machine.  bin/ gets every program of
# userspace/bin and services/init, linked with lib/cmd and with fake.c instead
# of the kernel; the test binary checks lib/cmd and then starts run.py.
HOST_SUITES += shell
.DEFAULT_GOAL := all

shell_SRC := tests/host/shell/main.c $(patsubst $(ROOT)/%,%,$(sort $(wildcard $(ROOT)/lib/cmd/*.c)))
shell_CFLAGS := -D_GNU_SOURCE -I$(ROOT)/lib/cmd/include -I$(ROOT)/tests/host/shell/include
shell_ARGS := build/host/shell/bin

SHELL_BIN := $(OUT)/shell/bin
SHELL_DIRS := $(sort $(patsubst $(ROOT)/%/,%,$(dir $(wildcard $(ROOT)/userspace/bin/*/*.c $(ROOT)/services/init/*.c))))
SHELL_FILES := $(sort $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/userspace/bin/*.c)))
SHELL_LIB := $(patsubst %,$(OUT)/shell/%.o,$(filter lib/%,$(shell_SRC)) tests/host/shell/fake.c)
SHELL_PROGRAMS :=

# $(1) name, $(2) sources
define SHELL_PROGRAM
SHELL_PROGRAMS += $(SHELL_BIN)/$(1)
$(SHELL_BIN)/$(1): $(patsubst %,$(OUT)/shell/%.o,$(2)) $(SHELL_LIB)
	@mkdir -p $$(@D)
	@$$(CC) $$(SAN) -o $$@ $$^ -lm
-include $(patsubst %,$(OUT)/shell/%.d,$(2))
endef
$(foreach d,$(SHELL_DIRS),$(eval $(call SHELL_PROGRAM,$(notdir $(d)),$(patsubst $(ROOT)/%,%,$(sort $(wildcard $(ROOT)/$(d)/*.c))))))
$(foreach f,$(SHELL_FILES),$(eval $(call SHELL_PROGRAM,$(basename $(notdir $(f))),$(f))))
-include $(OUT)/shell/tests/host/shell/fake.c.d

$(OUT)/shell/test: | $(SHELL_PROGRAMS)
