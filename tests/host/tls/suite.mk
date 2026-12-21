HOST_SUITES += tls
BEARSSL_SRC := $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/tls/bearssl/src/*.c $(ROOT)/lib/tls/bearssl/src/*/*.c))
TLS_SRC := lib/tls/tls.c lib/tls/cert.c lib/tls/trust.c lib/tls/crypto.c $(BEARSSL_SRC)
# The same configuration as on MiniOS.
include $(ROOT)/lib/tls/flags.mk
# BearSSL calls its virtual methods through pointers of a slightly different type.
TLS_CFLAGS := -fno-sanitize=function $(subst -Ilib/,-I$(ROOT)/lib/,$(LIB_CFLAGS_tls)) -I$(ROOT)/lib/tls/include -D_GNU_SOURCE
tls_SRC := tests/host/tls/test_tls.c $(TLS_SRC)
tls_CFLAGS := $(TLS_CFLAGS) -I$(ROOT)/lib/tls
