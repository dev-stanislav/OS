#ifndef _LIMITS_H
#define _LIMITS_H

#define CHAR_BIT 8
#define SCHAR_MAX 127
#define SCHAR_MIN (-128)
#define UCHAR_MAX 255
#ifdef __CHAR_UNSIGNED__
#define CHAR_MIN 0
#define CHAR_MAX UCHAR_MAX
#else
#define CHAR_MIN SCHAR_MIN
#define CHAR_MAX SCHAR_MAX
#endif
#define SHRT_MAX 32767
#define SHRT_MIN (-32768)
#define USHRT_MAX 65535
#define INT_MAX __INT_MAX__
#define INT_MIN (-INT_MAX - 1)
#define UINT_MAX (2U * INT_MAX + 1)
#define LONG_MAX __LONG_MAX__
#define LONG_MIN (-LONG_MAX - 1L)
#define ULONG_MAX (2UL * LONG_MAX + 1)
#define LLONG_MAX __LONG_LONG_MAX__
#define LLONG_MIN (-LLONG_MAX - 1LL)
#define ULLONG_MAX (2ULL * LLONG_MAX + 1)
#define SSIZE_MAX LONG_MAX
#define LONG_BIT (8 * __SIZEOF_LONG__)
#define WORD_BIT 32
#define MB_LEN_MAX 4

#define NAME_MAX 255
#define PATH_MAX 1024
#define PIPE_BUF 4096
#define OPEN_MAX 256
#define IOV_MAX 64
#define ARG_MAX 131072
#define NGROUPS_MAX 16
#define LOGIN_NAME_MAX 64
#define HOST_NAME_MAX 63
#define TTY_NAME_MAX 64
#define SYMLOOP_MAX 8
#define PAGE_SIZE 4096
#define PAGESIZE PAGE_SIZE
#define LINE_MAX 4096
#define RE_DUP_MAX 255
#define SEM_VALUE_MAX INT_MAX
#define PTHREAD_KEYS_MAX 128
#define PTHREAD_STACK_MIN 16384
#define PTHREAD_DESTRUCTOR_ITERATIONS 4
#define ATEXIT_MAX 32
#define _POSIX_PATH_MAX 256
#define _POSIX_NAME_MAX 14
#define _POSIX_ARG_MAX 4096
#define _POSIX_HOST_NAME_MAX 255
#define NZERO 20

#endif
