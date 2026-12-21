# Sample packages and the repository on the system image.  Included by the root
# Makefile; every directory packages/<id>/ is one package:
#   package.json, payload/**, app.json (applications)    see docs/PACKAGES.md
#   src/*.c *.cpp               one program, installed as $(PKG_PROGRAM_<id>)
#   build.py                    writes more payload into the directory it is given
#
# The private development key is created on demand and never leaves build/.
PKG_KEY := build/keys/development.key
PKG_PUBLIC := $(STAGE)/System/Config/keys/minios-development.json
PKG_REPOSITORY := $(STAGE)/System/Library/Repository
PKG_TOOLS := tools/mkpkg.py tools/p256.py

PKG_PROGRAM_lighthouse := lighthouse
PKG_PROGRAM_json := bin/json

PKG_IDS := $(patsubst packages/%/package.json,%,$(wildcard packages/*/package.json))
PKG_FILES := $(PKG_IDS:%=$(B)/packages/%.mpk)

.PHONY: packages
packages: $(PKG_REPOSITORY)/index.json $(PKG_PUBLIC)
$(B)/rootfs.manifest: $(PKG_REPOSITORY)/index.json $(PKG_PUBLIC)

$(PKG_KEY): | $(PKG_TOOLS)
	$(call say,GENKEY,$@)
	$(Q)$(PYTHON) tools/mkpkg.py genkey --if-missing --private $@ --public $(@:.key=.json)
$(PKG_PUBLIC): $(PKG_KEY)
	$(Q)$(PYTHON) tools/mkpkg.py genkey --if-missing --private $< --public $@
	@touch $@

define PACKAGE_PROGRAM
PKG_OBJ_$(1) := $(patsubst %,$(B)/obj/%.o,$(call src_of,packages/$(1)/src))
$(B)/packages/$(1)/$(PKG_PROGRAM_$(1)): $(patsubst %,$(B)/obj/%.o,$(call src_of,packages/$(1)/src)) $(CRT0) $(LIBS)
	$$(call say,LINK,packages/$(1))
	@mkdir -p $$(@D) $(B)/sym/packages
	$(Q)$(LD) $(ULDFLAGS) -o $(B)/sym/packages/$(1) $(CRT0) $$(PKG_OBJ_$(1)) --start-group $(LIBS) --end-group
	$(Q)$(OBJCOPY) --strip-all $(B)/sym/packages/$(1) $$@
$(B)/packages/$(1).mpk: $(B)/packages/$(1)/$(PKG_PROGRAM_$(1))
-include $(patsubst %,$(B)/obj/%.d,$(call src_of,packages/$(1)/src))
endef

define PACKAGE_SCRIPT
$(B)/packages/$(1).generated: packages/$(1)/build.py
	$$(call say,PYTHON,packages/$(1)/build.py)
	@mkdir -p $(B)/packages/$(1)
	$(Q)$(PYTHON) $$< $(B)/packages/$(1)
	@touch $$@
$(B)/packages/$(1).mpk: $(B)/packages/$(1).generated
endef

define PACKAGE
$(B)/packages/$(1).mpk: packages/$(1)/package.json $(wildcard packages/$(1)/app.json) $(call rwildcard,packages/$(1)/payload,*) \
    $(PKG_KEY) $(PKG_TOOLS)
	$$(call say,MKPKG,$(1))
	@mkdir -p $(B)/packages/$(1)
	$(Q)$(PYTHON) tools/mkpkg.py build packages/$(1) --key $(PKG_KEY) --arch $(ARCH) \
	  --add $(B)/packages/$(1) --output $$@
endef
$(foreach p,$(PKG_IDS),$(eval $(call PACKAGE,$(p))))
$(foreach p,$(PKG_IDS),$(if $(wildcard packages/$(p)/src),$(eval $(call PACKAGE_PROGRAM,$(p)))))
$(foreach p,$(PKG_IDS),$(if $(wildcard packages/$(p)/build.py),$(eval $(call PACKAGE_SCRIPT,$(p)))))

$(PKG_REPOSITORY)/index.json: $(PKG_FILES) tools/mkrepo.py
	$(call say,MKREPO,$@)
	$(Q)$(PYTHON) tools/mkrepo.py --output $(@D) --key $(PKG_KEY) --name MiniOS $(PKG_FILES)
