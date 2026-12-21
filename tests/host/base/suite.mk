HOST_SUITES += base
# Every source of the library is compiled and linked.  $(ROOT)/include appears a
# second time as a system directory, which cancels the earlier -I: the platform
# replacements of <minios/...> must be found first.
base_SRC := $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/base/*.cpp)) \
  $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/tests/host/base/*.cpp)) tests/host/platform/platform.c
base_CFLAGS := -isystem $(ROOT)/tests/host/platform/include -isystem $(ROOT)/include \
  -I$(ROOT)/lib/base/include
