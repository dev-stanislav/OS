# MiniOS programs compiled for the build machine (Linux): the desktop runs as
# ordinary processes with the sanitizers on, without a virtual machine.
#
#   make -C tests/native                  libraries, services and applications
#   make -C tests/native luma editor      only these programs
#   make -C tests/native SAN=0            optimised, without sanitizers
#
# Result: build/native/root (build/native-fast/root with SAN=0), a system root
# for MINIOS_ROOT:
#   /System/Library (assets), /System/Services/<name>, /System/Commands/<name>,
#   /Applications/<id>.miniapp/<id>, /System/Config
# The system interface below <minios.h> comes from tests/host/platform.
ROOT := $(patsubst %/tests/native/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

ifneq ($(CURDIR),$(ROOT))
# Every path below is relative to the root, like in the main Makefile.
GOALS := $(or $(MAKECMDGOALS),all)
.PHONY: $(GOALS)
$(firstword $(GOALS)):
	@+$(MAKE) --no-print-directory -C $(ROOT) -f tests/native/Makefile $(GOALS)
$(wordlist 2,99,$(GOALS)): $(firstword $(GOALS)) ;

else
SAN ?= 1
ifeq ($(SAN),1)
  OUT := build/native
  FLAGS := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -fno-sanitize=alignment
else
  OUT := build/native-fast
  FLAGS := -g -O2
endif
ifeq ($(LIVE),1)
  OUT := build/native-live
  FLAGS := -O2 -DMINIOS_X11=1
  LIVE_LIBS := -lxcb
endif
STAGE := $(OUT)/root
CC := clang
CXX := clang++
Q := $(if $(V),,@)

rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))
dirs_of = $(patsubst $(1)/%/,%,$(filter %/,$(wildcard $(1)/*/)))

LIB_NAMES := $(filter-out c,$(call dirs_of,lib))
ifeq ($(LIVE),1)
  LIB_NAMES := $(filter-out web quickjs,$(LIB_NAMES))
endif
FLAGS += -msse2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DMINIOS_NATIVE=1 \
  -DMINIOS_VERSION='"0.2.0"' -DMINIOS_REVISION='"native"' \
  -Itests/host/platform/include $(foreach l,$(LIB_NAMES),-Ilib/$(l)/include) -Iinclude
-include $(wildcard lib/*/flags.mk)

# Programs that make sense outside MiniOS; init needs to be process 1.
SERVICES := $(filter-out init,$(call dirs_of,services))
APPS := $(patsubst apps/%/app.json,%,$(wildcard apps/*/app.json))
EXAMPLES := $(patsubst examples/%/app.json,%,$(wildcard examples/*/app.json))
COMMANDS := $(filter minipkg play volume,$(call dirs_of,userspace/bin))

.PHONY: all libs assets $(SERVICES) $(APPS) $(EXAMPLES) $(COMMANDS)
all: assets $(SERVICES) $(APPS) $(COMMANDS)

assets:
	@mkdir -p $(STAGE)/System $(STAGE)/Applications
	@ln -sfn $(ROOT)/assets/dist $(STAGE)/System/Library
	@ln -sfn $(ROOT)/rootfs/files/System/Config $(STAGE)/System/Config

$(OUT)/obj/%.c.o: %.c
	@mkdir -p $(@D)
	$(Q)$(CC) $(FLAGS) -std=gnu11 $(EXTRA) -MMD -MP -c $< -o $@
$(OUT)/obj/%.cpp.o: %.cpp
	@mkdir -p $(@D)
	$(Q)$(CXX) $(FLAGS) -std=c++20 -fno-exceptions $(EXTRA) -MMD -MP -c $< -o $@

lib_src = $(sort $(call rwildcard,$(filter-out %/include %/arch %/tests,$(patsubst %/,%,$(filter %/,$(wildcard lib/$(1)/*/)))),*.c *.cpp) \
  $(wildcard lib/$(1)/*.c lib/$(1)/*.cpp))
# The archive is built under another name so that members of deleted sources
# do not stay in it.
define LIBRARY
OBJ_$(1) := $$(patsubst %,$(OUT)/obj/%.o,$$(call lib_src,$(1)))
$(OUT)/lib$(1).a: $$(OBJ_$(1))
	@ar rcs $$@.new $$^ && mv $$@.new $$@
$$(OBJ_$(1)): EXTRA := $$(LIB_CFLAGS_$(1))
LIBS += $(OUT)/lib$(1).a
DEPS += $$(OBJ_$(1):.o=.d)
endef
$(foreach l,$(LIB_NAMES),$(eval $(call LIBRARY,$(l))))
PLATFORM := $(OUT)/obj/tests/host/platform/platform.c.o
DEPS += $(PLATFORM:.o=.d)
libs: $(LIBS) $(PLATFORM)

# $(1) = target name, $(2) = path below the root, $(3) = source directory
define PROGRAM
OBJ_P_$(1) := $$(patsubst %,$(OUT)/obj/%.o,$$(sort $$(call rwildcard,$(3),*.c *.cpp)))
$(STAGE)/$(2): $$(OBJ_P_$(1)) $(PLATFORM) $(LIBS)
	@mkdir -p $$(@D)
	$(Q)$(CXX) $(FLAGS) -o $$@ $$(OBJ_P_$(1)) $(PLATFORM) -Wl,--start-group $(LIBS) -Wl,--end-group -lm -lpthread -lcrypt $(LIVE_LIBS)
$(1): $(STAGE)/$(2) | assets
DEPS += $$(OBJ_P_$(1):.o=.d)
endef
$(foreach s,$(SERVICES),$(eval $(call PROGRAM,$(s),System/Services/$(s),services/$(s))))
$(foreach c,$(COMMANDS),$(eval $(call PROGRAM,$(c),System/Commands/$(c),userspace/bin/$(c))))

# $(1) = application, $(2) = apps or examples
define BUNDLE
$(call PROGRAM,$(1),Applications/$(1).miniapp/$(1),$(2)/$(1))
$(1): $(STAGE)/Applications/$(1).miniapp/app.json
$(STAGE)/Applications/$(1).miniapp/app.json: $(wildcard $(2)/$(1)/app.json $(2)/$(1)/*.lang) \
    | $(wildcard $(2)/$(1)/resources)
	@mkdir -p $$(@D)
	@cp $$^ $$(@D)/
	@if [ -d $(2)/$(1)/resources ]; then cp -r $(2)/$(1)/resources/. $$(@D)/; fi
endef
$(foreach a,$(APPS),$(eval $(call BUNDLE,$(a),apps)))
$(foreach a,$(EXAMPLES),$(eval $(call BUNDLE,$(a),examples)))

-include $(DEPS)
endif
