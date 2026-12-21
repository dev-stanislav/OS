/* ELF validation and the initial stack image.  Pure code: no kernel
 * services besides the string functions, so the host tests can fuzz it. */
#include "elf.h"

#include <arch/memlayout.h>
#include <kernel/string.h>
#include <minios/process.h>

#if UINTPTR_MAX > 0xffffffffu
#define ELF_CLASS 2
#define ELF_MACHINE 62          /* EM_X86_64 */
struct elf_ehdr {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf_phdr {
    u32 type, flags;
    u64 offset, vaddr, paddr, filesz, memsz, align;
};
#define ELF_SHDR_SIZE 64
#else
#define ELF_CLASS 1
#define ELF_MACHINE 3           /* EM_386 */
struct elf_ehdr {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u32 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf_phdr {
    u32 type, offset, vaddr, paddr, filesz, memsz, flags, align;
};
#define ELF_SHDR_SIZE 40
#endif

#define ET_EXEC 2
#define ET_DYN 3
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_PHDR 6
#define PF_X 1
#define PF_W 2
#define PF_R 4
#define ELF_LOWEST 0x10000ul    /* nothing of a fixed image below 64 KiB */

size_t elf_header_size(void) { return sizeof(struct elf_ehdr); }

int elf_parse_header(const void *buf, size_t n, u64 file_size, struct elf_head *head)
{
    struct elf_ehdr eh;
    if (n < sizeof(eh) || file_size < sizeof(eh)) return -ENOEXEC;
    memcpy(&eh, buf, sizeof(eh));
    /* magic, class, little endian, version 1, System V ABI, ABI version 0 */
    static const u8 ident[9] = {0x7f, 'E', 'L', 'F', ELF_CLASS, 1, 1, 0, 0};
    if (memcmp(eh.ident, ident, sizeof(ident))) return -ENOEXEC;
    if ((eh.type != ET_EXEC && eh.type != ET_DYN) || eh.machine != ELF_MACHINE ||
        eh.version != 1 || eh.flags != 0 || eh.ehsize != sizeof(eh))
        return -ENOEXEC;
    if (eh.phentsize != sizeof(struct elf_phdr) || !eh.phnum || eh.phnum > ELF_MAX_PHDRS)
        return -ENOEXEC;
    /* Sections are not used, but a file that lies about them is no ELF. */
    if (eh.shnum && eh.shentsize != ELF_SHDR_SIZE) return -ENOEXEC;
    if (eh.shnum && (eh.shoff > file_size ||
                     (u64)eh.shnum * ELF_SHDR_SIZE > file_size - eh.shoff))
        return -ENOEXEC;
    size_t phsize = (size_t)eh.phnum * sizeof(struct elf_phdr);
    if (eh.phoff < sizeof(eh) || eh.phoff > file_size || phsize > file_size - eh.phoff)
        return -ENOEXEC;
    *head = (struct elf_head){.pie = eh.type == ET_DYN, .entry = (uintptr_t)eh.entry,
                              .phoff = eh.phoff, .phnum = eh.phnum, .phsize = phsize};
    return 0;
}

int elf_parse_segments(const struct elf_head *head, const void *phdrs, u64 file_size,
                       struct elf_image *image)
{
    const uintptr_t limit = USER_END;
    bool entry_ok = false, have_phdr = false;
    memset(image, 0, sizeof(*image));
    image->pie = head->pie;
    image->entry = head->entry;
    image->phnum = head->phnum;
    image->phentsize = sizeof(struct elf_phdr);

    for (unsigned i = 0; i < head->phnum; i++) {
        struct elf_phdr ph;
        memcpy(&ph, (const char *)phdrs + i * sizeof(ph), sizeof(ph));
        /* Programs here are static: nothing can load an interpreter. */
        if (ph.type == PT_INTERP) return -ENOEXEC;
        if (ph.type == PT_DYNAMIC && !head->pie) return -ENOEXEC;
        if (ph.type == PT_PHDR) {
            if (have_phdr || image->nloads) return -ENOEXEC;    /* once, before loads */
            have_phdr = true;
            continue;
        }
        if (ph.type != PT_LOAD || ph.memsz == 0) continue;

        if (image->nloads == ELF_MAX_LOADS) return -ENOEXEC;
        if (ph.filesz > ph.memsz || ph.offset > file_size || ph.filesz > file_size - ph.offset)
            return -ENOEXEC;
        if (ph.align > 1 && (ph.align & (ph.align - 1))) return -ENOEXEC;
        if ((ph.vaddr ^ ph.offset) & (PAGE_SIZE - 1)) return -ENOEXEC;
        if (ph.vaddr >= limit || ph.memsz > limit - ph.vaddr) return -ENOEXEC;
        if (!(ph.flags & (PF_R | PF_W | PF_X)) || (ph.flags & ~(u32)(PF_R | PF_W | PF_X)))
            return -ENOEXEC;
        if ((ph.flags & PF_W) && (ph.flags & PF_X)) return -ENOEXEC;    /* W^X */

        uintptr_t start = ALIGN_DOWN((uintptr_t)ph.vaddr, PAGE_SIZE);
        size_t lead = (uintptr_t)ph.vaddr - start;
        uintptr_t end = (uintptr_t)ph.vaddr + (uintptr_t)ph.memsz;
        if (end > limit - PAGE_SIZE) return -ENOEXEC;
        end = ALIGN_UP(end, PAGE_SIZE);
        if (!head->pie && start < ELF_LOWEST) return -ENOEXEC;
        if (image->nloads && start < image->hi) return -ENOEXEC;       /* order, overlap */
        if (!image->nloads) image->lo = start;
        image->hi = end;
        if (image->hi - image->lo > ELF_MAX_SPAN) return -ENOEXEC;

        struct elf_load *load = &image->loads[image->nloads++];
        load->start = start;
        load->size = end - start;
        load->offset = ph.offset - lead;
        load->file_bytes = ph.filesz ? lead + ph.filesz : 0;
        load->prot = PROT_READ | (ph.flags & PF_W ? PROT_WRITE : 0) |
                     (ph.flags & PF_X ? PROT_EXEC : 0);

        if ((ph.flags & PF_X) && head->entry >= ph.vaddr && head->entry - ph.vaddr < ph.filesz)
            entry_ok = true;
        /* The headers are in memory when a segment covers them in the file. */
        if (!image->phdr && head->phoff >= ph.offset &&
            head->phoff - ph.offset <= ph.filesz &&
            head->phsize <= ph.filesz - (head->phoff - ph.offset))
            image->phdr = (uintptr_t)ph.vaddr + (uintptr_t)(head->phoff - ph.offset);
    }
    return image->nloads && entry_ok ? 0 : -ENOEXEC;
}

/* --- The initial stack ---------------------------------------------------------- */
static size_t stack_words(const struct exec_stack *in)
{
    /* argc, argv + NULL, envp + NULL, auxv + AT_RANDOM, AT_EXECFN, AT_NULL */
    return 1 + (size_t)in->argc + 1 + in->envc + 1 + 2 * ((size_t)in->naux + 3);
}
static size_t stack_tail(const struct exec_stack *in)
{
    return ALIGN_UP(in->strings_size + strlen(in->execfn) + 1 + 16, (size_t)16);
}
size_t exec_stack_size(const struct exec_stack *in)
{
    return stack_tail(in) + ALIGN_UP(stack_words(in) * sizeof(uintptr_t), (size_t)16);
}

ssize_t exec_stack_build(void *buf, size_t size, uintptr_t top, const struct exec_stack *in)
{
    size_t tail = stack_tail(in), used = exec_stack_size(in);
    if (in->naux > EXEC_AUX_MAX || used > size || used > top || (top & 15)) return -E2BIG;
    char *end = (char *)buf + size, *image = end - used;
    uintptr_t at = top - tail;          /* user address of the strings */
    uintptr_t *w = (uintptr_t *)(void *)image;
    char *s = end - tail;
    memset(image, 0, used);
    memcpy(s, in->strings, in->strings_size);

    /* Every string must end inside the block, whatever the counts say. */
    const char *p = in->strings, *strings_end = in->strings + in->strings_size;
    *w++ = in->argc;
    for (unsigned i = 0; i < in->argc + in->envc; i++) {
        if (i == in->argc) *w++ = 0;
        const char *nul = p < strings_end ? memchr(p, 0, (size_t)(strings_end - p)) : NULL;
        if (!nul) return -E2BIG;
        *w++ = at + (uintptr_t)(p - in->strings);
        p = nul + 1;
    }
    if (!in->envc) *w++ = 0;
    *w++ = 0;

    size_t execfn_at = in->strings_size, random_at = execfn_at + strlen(in->execfn) + 1;
    memcpy(s + execfn_at, in->execfn, strlen(in->execfn) + 1);
    memcpy(s + random_at, in->random, 16);
    for (unsigned i = 0; i < in->naux; i++) {
        *w++ = in->aux[i][0];
        *w++ = in->aux[i][1];
    }
    *w++ = AT_RANDOM, *w++ = at + random_at;
    *w++ = AT_EXECFN, *w++ = at + execfn_at;
    *w++ = AT_NULL, *w++ = 0;
    return (ssize_t)used;
}
