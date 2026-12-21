# lib/archive: round trips against Python's zipfile, tarfile and zlib, hostile
# archives and fuzzing.
HOST_SUITES += archive
archive_SRC := tests/host/archive/main.cpp $(patsubst $(ROOT)/%,%,$(wildcard \
  $(ROOT)/lib/archive/*.c $(ROOT)/lib/archive/*.cpp))
archive_CFLAGS := -I$(ROOT)/lib/archive/include -fno-rtti
