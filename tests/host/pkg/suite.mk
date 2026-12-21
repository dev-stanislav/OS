# lib/pkg and the minipkg command: signatures, dependencies, transactions with
# simulated crashes, repositories (directories and HTTP); the sample packages.
HOST_SUITES += pkg
pkg_find = $(patsubst $(ROOT)/%,%,$(wildcard $(addprefix $(ROOT)/,$(1))))
pkg_SRC := $(call pkg_find,tests/host/pkg/*.cpp tests/host/pkg/*.c lib/pkg/*.cpp lib/archive/*.c lib/archive/*.cpp \
  lib/base/*.cpp lib/http/*.cpp lib/tls/*.c lib/tls/bearssl/src/*.c lib/tls/bearssl/src/*/*.c) \
  tests/host/platform/platform.c
-include $(ROOT)/lib/tls/flags.mk
pkg_CFLAGS := -fno-sanitize=function $(subst -Ilib/,-I$(ROOT)/lib/,$(LIB_CFLAGS_tls)) -D_GNU_SOURCE \
  -isystem $(ROOT)/tests/host/platform/include -isystem $(ROOT)/include -I$(ROOT) \
  $(foreach l,pkg archive base tls http,-I$(ROOT)/lib/$(l)/include)
