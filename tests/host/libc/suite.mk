# The MiniOS C library, compiled natively for x86_64 and compared with the
# library of the build machine.  All its symbols get the prefix ml_, so both
# live in one process; system calls go through the Linux personality.
ifeq ($(shell uname -sm),Linux x86_64)
HOST_SUITES += libc
LIBC_TESTS := $(sort $(wildcard libc/t_*.c libc/t_*.cpp))
libc_SRC := tests/host/libc/main.c $(LIBC_TESTS:%=tests/host/%) tests/host/libc/mini
libc_CFLAGS := -fno-builtin -Wno-format -DCXX_OURS='"$(OUT)/libc-cxx/ours"' -DCXX_REFERENCE='"$(OUT)/libc-cxx/reference"'

LIBC_SRC := $(filter-out lib/c/start/start.c,$(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/c/*/*.c))) \
  tests/host/libc/self.c tests/host/libc/linux/personality.c
LIBC_OBJ := $(LIBC_SRC:%=$(OUT)/libc-mini/%.o)
LIBC_FLAGS = $(SAN) -O1 -std=gnu11 -Wall -Wextra -Wno-unused-parameter -nostdinc -fno-builtin -ffreestanding -DLIBC_HOST_TEST \
  -fno-strict-aliasing -I$(ROOT)/lib/c/internal -isystem $(ROOT)/lib/c/include \
  -isystem $(shell clang -print-resource-dir)/include -I$(ROOT)/include

$(OUT)/libc-mini/%.c.o: $(ROOT)/%.c
	@mkdir -p $(@D)
	@$(CC) $(LIBC_FLAGS) -MMD -MP -c $< -o $@
$(OUT)/libc/tests/host/libc/mini.o: $(LIBC_OBJ)
	@mkdir -p $(@D)
	@ld.lld -r -o $@.tmp $^
	@llvm-nm --defined-only --extern-only --format=just-symbols $@.tmp | grep -v '^_*odr_asan\|^_*asan' | \
	  sed 's/\(.*\)/\1 ml_\1/' > $@.syms
	@llvm-objcopy --redefine-syms=$@.syms $@.tmp $@
-include $(LIBC_OBJ:.o=.d)

# The same C++ program with the library of MiniOS (on the C library of this
# machine) and with libstdc++.  The sanitizers need the latter in both.
libc: $(OUT)/libc-cxx/ours $(OUT)/libc-cxx/reference
CXX_FLAGS := -std=c++20 -Wall -Wextra -fno-exceptions
$(OUT)/libc-cxx/ours: $(ROOT)/tests/host/libc/cxx/trace.cpp $(wildcard $(ROOT)/lib/c/cxx/*.cpp $(ROOT)/lib/c/include/c++/*)
	@mkdir -p $(@D)
	@$(CXX) $(CXX_FLAGS) $(SAN) -fno-sanitize=vptr -fno-rtti -D_CXX_ASSERTIONS -nostdinc++ -isystem $(ROOT)/lib/c/include/c++ \
	  $(filter %.cpp,$^) -lpthread -lm -o $@
$(OUT)/libc-cxx/reference: $(ROOT)/tests/host/libc/cxx/trace.cpp
	@mkdir -p $(@D)
	@$(CXX) $(CXX_FLAGS) -g -O1 $< -lpthread -o $@
.DEFAULT_GOAL := all
endif
