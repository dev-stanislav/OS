# Third-party programs (see docs/PORTS.md).  Included by the root Makefile after
# the other PROGRAM lines and before the target "user".
PORT_DIR := userspace/ports
PORT_WARN := -Wno-unused-parameter -Wno-sign-compare -Wno-strict-prototypes
# These programs use only the C library.
ALL_LIBS := $(LIBS)
LIBS := $(B)/lib/libc.a

# ---------------------------------------------------------------------------
# Lua: unmodified sources, configured here
# ---------------------------------------------------------------------------
LUA_DIR := $(PORT_DIR)/lua/src
LUA_CORE := $(filter-out %/lua.c %/luac.c,$(wildcard $(LUA_DIR)/*.c))
LUA_SEARCH := /Library/Lua/5.4/?.lua;/Library/Lua/5.4/?/init.lua;./?.lua;./?/init.lua
LUA_FLAGS := $(PORT_WARN) -DLUA_USE_POSIX -DLUA_COMPAT_5_3 -DLUA_PATH_DEFAULT='"$(LUA_SEARCH)"' \
  -DLUA_CPATH_DEFAULT='"/Library/Lua/5.4/?.so"' -DLUA_TMPNAMTEMPLATE='"/Temporary/lua_XXXXXX"'
$(LUA_DIR:%=$(B)/obj/%)/%.c.o: EXTRA_FLAGS := $(LUA_FLAGS)
$(eval $(call PROGRAM,System/Commands/lua,$(LUA_CORE) $(LUA_DIR)/lua.c))
$(eval $(call PROGRAM,System/Commands/luac,$(LUA_CORE) $(LUA_DIR)/luac.c))

# ---------------------------------------------------------------------------
# Tiny C Compiler: compiles for the machine that it runs on
# ---------------------------------------------------------------------------
TCC_DIR := $(PORT_DIR)/tcc
TCC_GLUE := $(PORT_DIR)/tcc-minios
TCC_CPU := $(if $(filter i686,$(ARCH)),i386,x86_64)
TCC_SRC := $(patsubst %,$(TCC_DIR)/%.c,tcc libtcc tccpp tccgen tccelf tccasm $(TCC_CPU)-gen \
  $(TCC_CPU)-link i386-asm) $(sort $(wildcard $(TCC_GLUE)/*.c))
TCC_FLAGS := -DONE_SOURCE=0 -DTCC_TARGET_$(if $(filter i386,$(TCC_CPU)),I386,X86_64) \
  -I$(TCC_GLUE) -I$(TCC_DIR)
$(TCC_DIR:%=$(B)/obj/%)/%.c.o: EXTRA_FLAGS := $(TCC_FLAGS) $(PORT_WARN) -Wno-pointer-sign \
  -Wno-unused-but-set-variable -Wno-unused-result -Wno-string-plus-int -Wno-parentheses \
  -Wno-implicit-fallthrough -Wno-format-security
$(TCC_GLUE:%=$(B)/obj/%)/%.c.o: EXTRA_FLAGS := $(TCC_FLAGS) $(PORT_WARN)
$(TCC_GLUE:%=$(B)/obj/%)/runtime/%.c.o: EXTRA_FLAGS := -ffreestanding -fno-builtin
$(eval $(call PROGRAM,System/Commands/tcc,$(TCC_SRC)))
LIBS := $(ALL_LIBS)

# /Developer: what tcc needs to build programs inside MiniOS, and examples.
DEV := $(STAGE)/Developer
DEV_HEADERS := $(patsubst lib/c/include/%,%,$(filter-out lib/c/include/c++/%,$(call rwildcard,lib/c/include,*.h))) \
  $(patsubst include/%,%,$(wildcard include/minios/*.h)) \
  $(notdir $(wildcard $(TCC_GLUE)/include/*.h))
DEV_LIBS := $(DEV)/lib/crt0.o $(DEV)/lib/libc.a $(DEV)/lib/libtcc1.a $(DEV)/lib/libm.a $(DEV)/lib/libpthread.a
DEV_EXAMPLES := $(patsubst sdk/%,%,$(call rwildcard,sdk/examples/c,*))
DEV_FILES := $(DEV_HEADERS:%=$(DEV)/include/%) $(DEV_LIBS) $(DEV_EXAMPLES:%=$(DEV)/%) \
  $(DEV)/licenses/lua.txt $(DEV)/licenses/tcc.txt
PROGRAMS += $(DEV_FILES)

define INSTALL_FILE
	@mkdir -p $(@D)
	$(Q)cp $< $@
endef
$(DEV)/include/%.h: lib/c/include/%.h
	$(INSTALL_FILE)
$(DEV)/include/%.h: include/%.h
	$(INSTALL_FILE)
$(DEV)/include/%.h: $(TCC_GLUE)/include/%.h
	$(INSTALL_FILE)
$(DEV)/examples/%: sdk/examples/%
	$(INSTALL_FILE)
$(DEV)/licenses/lua.txt: $(PORT_DIR)/lua/LICENSE
	$(INSTALL_FILE)
$(DEV)/licenses/tcc.txt: $(TCC_DIR)/COPYING
	$(INSTALL_FILE)
$(DEV)/lib/crt0.o: $(CRT0)
	$(INSTALL_FILE)
$(DEV)/lib/libc.a: $(B)/lib/libc.a
	$(call say,STRIP,$(@:$(STAGE)/%=%))
	@mkdir -p $(@D)
	$(Q)$(OBJCOPY) --strip-debug $< $@
TCC_RUNTIME := $(patsubst %,$(B)/obj/$(TCC_GLUE)/runtime/%.o,builtins.c alloca_$(TCC_CPU).asm)
$(DEV)/lib/libtcc1.a: $(TCC_RUNTIME)
	$(call say,AR,$(@:$(STAGE)/%=%))
	@mkdir -p $(@D)
	@rm -f $@
	$(Q)$(AR) rcs $@ $^
	$(Q)$(OBJCOPY) --strip-debug $@
# The C library contains <math.h> and <pthread.h>; -lm and -lpthread are
# accepted because makefiles use them.
$(DEV)/lib/libm.a $(DEV)/lib/libpthread.a:
	@mkdir -p $(@D)
	$(Q)$(AR) rcs $@

.PHONY: ports
ports: $(addprefix $(STAGE)/System/Commands/,lua luac tcc) $(DEV_FILES)
