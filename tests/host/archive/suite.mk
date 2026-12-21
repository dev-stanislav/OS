# lib/archive: round trips against Python's zipfile, tarfile and zlib, hostile
# archives and fuzzing; the commands zip, unzip, gzip and gunzip.
HOST_SUITES += archive
archive_SRC := $(addprefix tests/host/archive/,main.cpp zip.cpp unzip.cpp gzip.c gunzip.c) $(patsubst $(ROOT)/%,%,$(wildcard \
  $(ROOT)/lib/archive/*.c $(ROOT)/lib/archive/*.cpp))
archive_CFLAGS := -I$(ROOT) -I$(ROOT)/lib/archive/include -fno-rtti
