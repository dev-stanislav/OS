# The library must not call itself through builtins (a loop in memset() would
# become a call to memset()) and needs its private headers.
LIB_CFLAGS_c := -ffreestanding -fno-builtin -fno-strict-aliasing -Ilib/c/internal
