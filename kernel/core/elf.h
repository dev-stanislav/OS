/* ELF executables and the first stack of a program: the parts of exec that
 * are pure functions over buffers (also run by the host tests). */
#pragma once

#include <kernel/types.h>

#define ELF_MAX_PHDRS 64
#define ELF_MAX_LOADS 16
#define ELF_MAX_SPAN (1ul << 30)        /* lowest to highest address of an image */

/* What the file header says, validated. */
struct elf_head {
    bool pie;                   /* ET_DYN: position independent */
    uintptr_t entry;
    u64 phoff;                  /* program header table in the file */
    u16 phnum;
    size_t phsize;              /* bytes of the whole table */
};

struct elf_load {
    uintptr_t start;            /* page aligned, without the load bias */
    size_t size;                /* page aligned */
    u64 offset;                 /* page aligned file offset of `start` */
    u64 file_bytes;             /* leading bytes that come from the file */
    u32 prot;                   /* PROT_* */
};
struct elf_image {
    bool pie;
    uintptr_t entry;
    uintptr_t phdr;             /* program headers in memory, 0 = not loaded */
    u16 phnum, phentsize;
    uintptr_t lo, hi;           /* page aligned extent of all segments */
    unsigned nloads;
    struct elf_load loads[ELF_MAX_LOADS];       /* ascending, disjoint */
};

/* Bytes to read from the start of the file for elf_parse_header(). */
size_t elf_header_size(void);
/* Both return 0 or -ENOEXEC; nothing in the file is trusted. */
int elf_parse_header(const void *buf, size_t n, u64 file_size, struct elf_head *head);
int elf_parse_segments(const struct elf_head *head, const void *phdrs, u64 file_size,
                       struct elf_image *image);

/* --- The initial stack ------------------------------------------------------ */
#define AT_NULL 0
#define AT_PHDR 3
#define AT_PHENT 4
#define AT_PHNUM 5
#define AT_PAGESZ 6
#define AT_BASE 7
#define AT_ENTRY 9
#define AT_UID 11
#define AT_EUID 12
#define AT_GID 13
#define AT_EGID 14
#define AT_SECURE 23
#define AT_RANDOM 25
#define AT_EXECFN 31

#define EXEC_ARG_MAX (256u * 1024)      /* strings and pointers together */
#define EXEC_AUX_MAX 16

struct exec_stack {
    const char *strings;        /* argc + envc strings, each with its NUL */
    size_t strings_size;
    unsigned argc, envc;
    const char *execfn;         /* AT_EXECFN */
    const u8 *random;           /* 16 bytes for AT_RANDOM */
    unsigned naux;              /* further pairs, without AT_NULL */
    uintptr_t aux[EXEC_AUX_MAX][2];
};
/* Bytes exec_stack_build() needs at most. */
size_t exec_stack_size(const struct exec_stack *in);
/* Build the image at the END of buf, to be placed so that it ends at the
 * 16-byte aligned user address `top`:
 *     sp -> argc, argv[], NULL, envp[], NULL, auxv[], ..., strings, random
 * Returns the bytes used (the image is buf + size - used and starts at the
 * stack pointer, which is 16-byte aligned) or -E2BIG. */
ssize_t exec_stack_build(void *buf, size_t size, uintptr_t top, const struct exec_stack *in);
