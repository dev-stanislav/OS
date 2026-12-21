HOST_SUITES += http
http_SRC = tests/host/http/test_http.cpp tests/host/http/curl_main.cpp \
  $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/http/*.cpp)) $(TLS_SRC)
# TLS_SRC comes from ../tls/suite.mk; make reads this file first, so expand late.
http_CFLAGS = $(TLS_CFLAGS) -I$(ROOT)/lib/http/include -I$(ROOT)/lib/http -I$(ROOT)/tests/host/tls \
  -DMINIOS_VERSION='"0.2-test"'
