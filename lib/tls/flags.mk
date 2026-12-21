# BearSSL 0.6, unmodified.  Randomness, time and the choice of algorithms are
# our business (tls.c), so its operating system hooks are off.  The AES-NI,
# PCLMUL and SSE2 code is compiled with per-function targets and only selected
# after CPUID says the instructions exist; everything else is constant-time C.
LIB_CFLAGS_tls := -Ilib/tls/bearssl/inc -Ilib/tls/bearssl/src \
  -DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 \
  -DBR_RDRAND=0 -Wno-strict-prototypes
