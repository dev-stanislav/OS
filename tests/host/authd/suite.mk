HOST_SUITES += authd
# The test framework of the base suite; crypt.c stands in for the libc of MiniOS.
authd_SRC := $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/base/*.cpp)) \
  $(patsubst $(ROOT)/%,%,$(filter-out %/main.cpp,$(wildcard $(ROOT)/services/authd/*.cpp))) \
  $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/tests/host/authd/*.cpp)) \
  tests/host/base/main.cpp tests/host/authd/crypt.c tests/host/platform/platform.c
authd_CFLAGS := -I$(ROOT)/tests/host/authd/include -isystem $(ROOT)/tests/host/platform/include \
  -isystem $(ROOT)/include -I$(ROOT)/lib/base/include -I$(ROOT)/services
