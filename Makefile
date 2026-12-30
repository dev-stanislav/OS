# MiniOS build system.  `make help` lists the targets.
#
# Needs: GNU make, clang, lld, llvm-{ar,nm,objcopy}, nasm, python3 (standard
# library only).  Running needs QEMU; `make iso` needs GRUB tools + xorriso.
# Works on Linux, WSL, macOS (LLVM from Homebrew) and MSYS2 UCRT64.

ARCH ?= i686
MODE ?= debug
WERROR ?= 0
V ?= 0

ifeq ($(ARCH),i686)
  KARCH := i386
  TRIPLE := i686-none-elf
  LD_EMULATION := elf_i386
  NASM_FORMAT := elf32
  ARCH_KCFLAGS := -march=i686
  ARCH_UCFLAGS := -march=i686 -msse2 -mfpmath=sse
  QEMU ?= qemu-system-i386
else ifeq ($(ARCH),x86_64)
  KARCH := x86_64
  TRIPLE := x86_64-none-elf
  LD_EMULATION := elf_x86_64
  NASM_FORMAT := elf64
  ARCH_KCFLAGS := -mcmodel=kernel -mno-red-zone
  ARCH_UCFLAGS :=
  QEMU ?= qemu-system-x86_64
else
  $(error ARCH must be i686 or x86_64, not "$(ARCH)")
endif

CC := clang
CXX := clang++
LD := ld.lld
AR := llvm-ar
NM := llvm-nm
OBJCOPY := llvm-objcopy
NASM := nasm
PYTHON ?= python3

VERSION := 0.2.0
GIT_REV := $(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)

B := build/$(ARCH)-$(MODE)
STAGE := $(B)/rootfs
DISK ?= images/minios-$(ARCH).img
DISK_MB ?= 512
RAM ?= 512
CMDLINE ?=

ifeq ($(V),1)
  Q :=
  say = @:
else
  Q := @
  say = @printf '  %-8s %s\n' $(1) $(2)
endif

ifeq ($(MODE),debug)
  OPT := -O2 -g -DCONFIG_DEBUG=1
else ifeq ($(MODE),release)
  OPT := -O2 -g -DNDEBUG
else
  $(error MODE must be debug or release, not "$(MODE)")
endif

WARN := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -Wno-gnu-zero-variadic-macro-arguments
CWARN := $(WARN) -Werror=implicit-function-declaration -Werror=return-type \
  -Werror=int-conversion -Werror=incompatible-pointer-types -Wstrict-prototypes
ifeq ($(WERROR),1)
  WARN += -Werror
  CWARN += -Werror
endif

CLANG_INCLUDE := $(shell $(CC) -print-resource-dir)/include
VERSION_FLAGS := -DMINIOS_VERSION='"$(VERSION)"' -DMINIOS_REVISION='"$(GIT_REV)"'

# Recursive wildcard: $(call rwildcard,dir1 dir2,*.c *.asm)
rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))

.PHONY: all help kernel user rootfs initrd disk reset-disk iso run run-iso debug \
  test test-host test-tools test-kernel test-boot test-gui lint clean legacy sdk FORCE
all: kernel user initrd

help:
	@echo "MiniOS $(VERSION) - make [ARCH=i686|x86_64] [MODE=debug|release] [V=1] target"
	@echo
	@echo "  all          kernel, userspace and init ramdisk (default)"
	@echo "  run          boot the persistent disk image $(DISK) in QEMU"
	@echo "  run-iso      boot the live ISO in QEMU"
	@echo "  debug        like run, but wait for GDB on localhost:1234"
	@echo "  disk         create the disk image, or update system files on it"
	@echo "  reset-disk   recreate the disk image (ERASES files saved in MiniOS)"
	@echo "  iso          bootable BIOS + UEFI image $(B)/minios.iso"
	@echo "  test         every automated test"
	@echo "  test-host    unit tests compiled for the build machine (ASan, UBSan)"
	@echo "  test-kernel  in-kernel tests in QEMU"
	@echo "  test-boot    boot and shell smoke tests in QEMU"
	@echo "  test-gui     desktop scenarios with real mouse and keyboard input"
	@echo "  lint         static analysis"
	@echo "  legacy       the original 0.1 kernel (kernel/src)"
	@echo "  clean        remove build/ (disk images are kept)"

# ---------------------------------------------------------------------------
# Kernel
# ---------------------------------------------------------------------------
KDIRS := kernel/core kernel/mm kernel/fs kernel/ipc kernel/drivers kernel/net \
  kernel/lib kernel/arch/x86 kernel/arch/$(KARCH)
KSRC := $(sort $(call rwildcard,$(KDIRS),*.c *.asm))
KOBJ := $(KSRC:%=$(B)/obj/%.o)
KERNEL_LD := kernel/arch/$(KARCH)/kernel.ld

KINCLUDE := -Ikernel/include -Ikernel/arch/$(KARCH)/include -Ikernel/arch/x86/include -Iinclude
KCFLAGS := --target=$(TRIPLE) $(ARCH_KCFLAGS) -std=gnu11 $(OPT) $(CWARN) \
  -ffreestanding -mgeneral-regs-only -fno-stack-protector -fno-pic -fno-pie \
  -fno-omit-frame-pointer -fno-strict-aliasing -fno-common -fwrapv \
  -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables \
  -nostdinc -isystem $(CLANG_INCLUDE) $(KINCLUDE) -D__MINIOS_KERNEL__=1 $(VERSION_FLAGS)
KLDFLAGS := -m $(LD_EMULATION) -T $(KERNEL_LD) -nostdlib --gc-sections \
  -z max-page-size=4096 -z noexecstack --build-id=none --no-warn-mismatch

kernel: $(B)/kernel

$(B)/obj/kernel/%.c.o: kernel/%.c Makefile
	$(call say,CC,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) $(KCFLAGS) -MMD -MP -c $< -o $@
$(B)/obj/kernel/%.asm.o: kernel/%.asm Makefile
	$(call say,NASM,$<)
	@mkdir -p $(@D)
	$(Q)$(NASM) -f $(NASM_FORMAT) -g -F dwarf -Ikernel/arch/$(KARCH)/ -Ikernel/arch/x86/ -MD $(@:.o=.d) -o $@ $<

# Two passes: the second embeds the symbol table used by panic backtraces.
# The table is linked after all code, so code addresses do not move.
$(B)/kernel.pass1: $(KOBJ) $(KERNEL_LD) $(B)/obj/ksyms0.o
	$(call say,LD,$@)
	$(Q)$(LD) $(KLDFLAGS) -o $@ $(KOBJ) $(B)/obj/ksyms0.o
$(B)/obj/ksyms0.c: tools/ksyms.py
	@mkdir -p $(@D)
	$(Q)$(PYTHON) tools/ksyms.py --empty $@
$(B)/obj/ksyms1.c: $(B)/kernel.pass1 tools/ksyms.py
	$(call say,SYMS,$@)
	$(Q)$(NM) -n --defined-only $< > $(B)/obj/ksyms.txt
	$(Q)$(PYTHON) tools/ksyms.py $(B)/obj/ksyms.txt $@
$(B)/obj/ksyms%.o: $(B)/obj/ksyms%.c
	$(Q)$(CC) $(KCFLAGS) -c $< -o $@
$(B)/kernel.elf: $(B)/kernel.pass1 $(B)/obj/ksyms1.o
	$(call say,LD,$@)
	$(Q)$(LD) $(KLDFLAGS) -Map=$(B)/kernel.map -o $@ $(KOBJ) $(B)/obj/ksyms1.o
# The bootable file: 32-bit ELF container (multiboot), no debug information.
$(B)/kernel: $(B)/kernel.elf
	$(call say,OBJCOPY,$@)
ifeq ($(ARCH),x86_64)
	$(Q)$(OBJCOPY) --strip-debug -O elf32-i386 $< $@
else
	$(Q)$(OBJCOPY) --strip-debug $< $@
endif

# ---------------------------------------------------------------------------
# Userspace libraries: every directory lib/<name> becomes lib<name>.a
# ---------------------------------------------------------------------------
LIB_NAMES := $(sort $(patsubst lib/%/,%,$(filter %/,$(wildcard lib/*/))))
UINCLUDE := $(foreach l,$(LIB_NAMES),$(if $(wildcard lib/$(l)/include),-isystem lib/$(l)/include)) \
  -isystem $(CLANG_INCLUDE) -Iinclude
UFLAGS := --target=$(TRIPLE) $(ARCH_UCFLAGS) $(OPT) -D__minios__=1 -nostdinc $(UINCLUDE) \
  -fno-pic -fno-pie -fno-stack-protector -fno-omit-frame-pointer -fno-common \
  -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables $(VERSION_FLAGS)
UCFLAGS := $(UFLAGS) -std=gnu11 $(CWARN)
# The C++ headers come first: <cstdlib> and friends wrap the C ones.
UCXXFLAGS := -isystem lib/c/include/c++ $(UFLAGS) -std=c++20 $(WARN) -fno-exceptions -fno-rtti \
  -fno-threadsafe-statics -nostdinc++
# lib/<name>/flags.mk may add LIB_CFLAGS_<name> (for vendored code).
-include $(wildcard lib/*/flags.mk)

lib_src = $(sort $(call rwildcard,$(filter-out lib/$(1)/include lib/$(1)/arch lib/$(1)/tests,$(patsubst %/,%,$(wildcard lib/$(1)/*/))),*.c *.cpp *.asm) \
  $(wildcard lib/$(1)/*.c lib/$(1)/*.cpp lib/$(1)/*.asm) \
  $(wildcard lib/$(1)/arch/$(KARCH)/*.c lib/$(1)/arch/$(KARCH)/*.asm))
CRT0 := $(B)/obj/lib/c/arch/$(KARCH)/crt0.asm.o

define LIBRARY
LIBOBJ_$(1) := $$(filter-out $(CRT0),$$(patsubst %,$(B)/obj/%.o,$$(call lib_src,$(1))))
$(B)/lib/lib$(1).a: $$(LIBOBJ_$(1))
	$$(call say,AR,$$@)
	@mkdir -p $$(@D)
	@rm -f $$@
	$(Q)$(AR) rcs $$@ $$(LIBOBJ_$(1))
$$(LIBOBJ_$(1)): EXTRA_FLAGS := $$(LIB_CFLAGS_$(1))
LIBS += $(B)/lib/lib$(1).a
endef
$(foreach l,$(LIB_NAMES),$(eval $(call LIBRARY,$(l))))

# MiniOS library headers are -isystem paths. Track those as dependencies too,
# so incremental builds never link a new library against stale client objects.
$(B)/obj/%.c.o: %.c Makefile
	$(call say,CC,$<)
	@mkdir -p $(@D)
	$(Q)$(CC) $(UCFLAGS) $(EXTRA_FLAGS) -MD -MP -c $< -o $@
$(B)/obj/%.cpp.o: %.cpp Makefile
	$(call say,CXX,$<)
	@mkdir -p $(@D)
	$(Q)$(CXX) $(UCXXFLAGS) $(EXTRA_FLAGS) -MD -MP -c $< -o $@
$(B)/obj/%.asm.o: %.asm Makefile
	$(call say,NASM,$<)
	@mkdir -p $(@D)
	$(Q)$(NASM) -f $(NASM_FORMAT) -MD $(@:.o=.d) -o $@ $<

# ---------------------------------------------------------------------------
# Programs.  Unused library members are discarded by the linker, so every
# program simply links against every library.
#   userspace/bin/<name>.c, .cpp or <name>/          -> /System/Commands/<name>
#   services/<name>/                                 -> /System/Services/<name>
#   apps/<name>/ (with app.json)  -> /Applications/<name>.miniapp/<name>
#   tests/user/<name>.c or tests/user/<name>/        -> /Developer/Tests/<name>
# ---------------------------------------------------------------------------
ULDFLAGS := -m $(LD_EMULATION) -static -nostdlib --gc-sections -e _start \
  -z max-page-size=4096 -z noexecstack -z separate-code --build-id=none
ifeq ($(ARCH),i686)
  ULDFLAGS += --image-base=0x00400000
else
  ULDFLAGS += --image-base=0x00400000
endif

PROGRAMS :=
# $(1) = install path below the root, $(2) = sources
define PROGRAM
PROGRAMS += $(STAGE)/$(1)
$(STAGE)/$(1): $(patsubst %,$(B)/obj/%.o,$(2)) $(CRT0) $(LIBS)
	$$(call say,LINK,$(1))
	@mkdir -p $$(@D) $(dir $(B)/sym/$(1))
	$(Q)$(LD) $(ULDFLAGS) -o $(B)/sym/$(1) $(CRT0) $(patsubst %,$(B)/obj/%.o,$(2)) --start-group $(LIBS) --end-group
	$(Q)$(OBJCOPY) --strip-all $(B)/sym/$(1) $$@
UOBJ += $(patsubst %,$(B)/obj/%.o,$(2))
endef

dirs_of = $(patsubst $(1)/%/,%,$(filter %/,$(wildcard $(1)/*/)))
src_of = $(sort $(call rwildcard,$(1),*.c *.cpp))
$(foreach s,$(wildcard userspace/bin/*.c userspace/bin/*.cpp),$(eval $(call PROGRAM,System/Commands/$(basename $(notdir $(s))),$(s))))
$(foreach d,$(call dirs_of,userspace/bin),$(eval $(call PROGRAM,System/Commands/$(d),$(call src_of,userspace/bin/$(d)))))
$(foreach d,$(call dirs_of,services),$(eval $(call PROGRAM,System/Services/$(d),$(call src_of,services/$(d)))))
APP_NAMES := $(patsubst apps/%/app.json,%,$(wildcard apps/*/app.json))
$(foreach d,$(APP_NAMES),$(eval $(call PROGRAM,Applications/$(d).miniapp/$(d),$(call src_of,apps/$(d)))))
$(foreach s,$(wildcard tests/user/*.c tests/user/*.cpp),$(eval $(call PROGRAM,Developer/Tests/$(basename $(notdir $(s))),$(s))))
$(foreach d,$(call dirs_of,tests/user),$(eval $(call PROGRAM,Developer/Tests/$(d),$(call src_of,tests/user/$(d)))))

include userspace/ports/rules.mk

user: $(PROGRAMS)

# These are Windows input files for wincompat, never host build tools.
WIN_EXAMPLES := $(patsubst examples/windows/%.c,$(STAGE)/Library/Windows/%.exe,$(wildcard examples/windows/*.c))
WIN_EXAMPLES += $(STAGE)/Library/Windows/ArcadeSetup.exe
WIN_ARCADE := examples/windows/win.h $(wildcard examples/windows/games/*) tools/arcade.py tools/winexamples.py
$(STAGE)/Library/Windows/ArcadeSetup.exe: $(WIN_ARCADE)
	$(call say,PE,$@)
	$(Q)$(PYTHON) tools/arcade.py $@
$(STAGE)/Library/Windows/%.exe: examples/windows/%.c examples/windows/win.h tools/winexamples.py
	$(call say,PE,$@)
	$(Q)$(PYTHON) tools/winexamples.py $@

# ---------------------------------------------------------------------------
# Root filesystem, images
# ---------------------------------------------------------------------------
# The manifest lists every file with owner and mode, so that images are the
# same no matter what the build machine's filesystem supports.
ROOTFS_STATIC := $(call rwildcard,rootfs assets/dist,*) $(wildcard apps/*/app.json apps/*/*.lang) $(call rwildcard,$(wildcard apps/*/resources),*)
rootfs: $(B)/rootfs.manifest
$(B)/rootfs.manifest: $(PROGRAMS) $(WIN_EXAMPLES) $(ROOTFS_STATIC) tools/rootfs.py
	$(call say,ROOTFS,$@)
	$(Q)$(PYTHON) tools/rootfs.py --stage $(STAGE) --version $(VERSION) --revision $(GIT_REV) --arch $(ARCH) --output $@

initrd: $(B)/initrd.tar
$(B)/initrd.tar: $(B)/rootfs.manifest tools/mkinitrd.py
	$(call say,INITRD,$@)
	$(Q)$(PYTHON) tools/mkinitrd.py --manifest $< --output $@

disk: $(B)/kernel $(B)/rootfs.manifest
	$(Q)$(PYTHON) tools/mkdisk.py update --image $(DISK) --size-mb $(DISK_MB) \
	  --manifest $(B)/rootfs.manifest --kernel $(B)/kernel
reset-disk: $(B)/kernel $(B)/rootfs.manifest
	$(Q)$(PYTHON) tools/mkdisk.py create --force --image $(DISK) --size-mb $(DISK_MB) \
	  --manifest $(B)/rootfs.manifest --kernel $(B)/kernel

# Opt-in only. The normal system and developer builds stay offline.
.PHONY: native-initrd native-iso desktop-iso linux-iso
ifeq ($(ARCH),x86_64)
native-initrd: $(B)/initrd.tar
	$(Q)$(PYTHON) tools/nativekit.py --initrd $< --output $(B)/native.tar $(NATIVE_FLAGS)
native-iso: native-initrd $(B)/kernel
	$(Q)$(PYTHON) tools/mkiso.py --kernel $(B)/kernel --initrd $(B)/native.tar --output $(B)/minios-native.iso
desktop-iso: native-initrd $(B)/kernel
	$(Q)$(PYTHON) tools/livekit.py --build $(B) --output $(B)/minios-desktop.iso $(DESKTOP_FLAGS)
linux-iso: native-initrd
	$(Q)$(PYTHON) tools/livekit.py --build $(B) --linux-only --output $(B)/minios-linux.iso $(DESKTOP_FLAGS)
else
native-initrd native-iso desktop-iso linux-iso:
	@echo 'The native client requires ARCH=x86_64.' >&2
	@exit 1
endif

iso: $(B)/minios.iso
$(B)/minios.iso: $(B)/kernel $(B)/initrd.tar tools/mkiso.py $(wildcard boot/grub/*)
	$(call say,ISO,$@)
	$(Q)$(PYTHON) tools/mkiso.py --kernel $(B)/kernel --initrd $(B)/initrd.tar --output $@

QEMU_DEVICES := -vga std -device ac97,audiodev=snd0 -audiodev none,id=snd0 \
  -netdev user,id=net0 -device e1000,netdev=net0 -device isa-debug-exit,iobase=0xf4,iosize=0x04
QEMU_FLAGS ?=
run: kernel disk
	-$(QEMU) -m $(RAM) $(QEMU_DEVICES) -kernel $(B)/kernel -append "root=auto $(CMDLINE)" \
	  -drive file=$(DISK),format=raw,if=ide,cache=writeback -serial stdio $(QEMU_FLAGS)
debug: kernel disk
	-$(QEMU) -m $(RAM) $(QEMU_DEVICES) -kernel $(B)/kernel -append "root=auto $(CMDLINE)" \
	  -drive file=$(DISK),format=raw,if=ide,cache=writeback -serial stdio -s -S $(QEMU_FLAGS)
run-iso: iso
	-$(QEMU) -m $(RAM) $(QEMU_DEVICES) -cdrom $(B)/minios.iso -boot d -serial stdio $(QEMU_FLAGS)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
test: test-host test-kernel test-boot test-gui
test-host: test-tools
	$(Q)$(MAKE) --no-print-directory -C tests/host
test-tools:
	$(Q)$(PYTHON) -B -m unittest discover -s tests/tools
test-kernel: kernel
	$(Q)$(PYTHON) tests/run.py --arch $(ARCH) --mode $(MODE) kernel
test-boot: kernel initrd disk
	$(Q)$(PYTHON) tests/run.py --arch $(ARCH) --mode $(MODE) boot
test-gui: kernel initrd
	$(Q)$(PYTHON) tests/run.py --arch $(ARCH) --mode $(MODE) gui

lint:
	$(Q)$(PYTHON) tools/lint.py

legacy:
	$(MAKE) -C kernel

clean:
	rm -rf build

-include $(KOBJ:.o=.d) $(UOBJ:.o=.d) $(foreach l,$(LIB_NAMES),$(LIBOBJ_$(l):.o=.d))

# Sample packages and the repository of the image (docs/PACKAGES.md).
include packages/packages.mk
