# Upstream QuickJS. Keep the default stack checks. The browser never links
# quickjs-libc, the command line interpreter or the host OS modules.
LIB_CFLAGS_quickjs := -DCONFIG_VERSION=\"2026-06-04\" -Wno-sign-compare -Wno-unused-but-set-variable -Wno-unused-variable
