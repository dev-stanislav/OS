/* Static linker of the Tiny C Compiler for MiniOS executables.
 *
 * tccelf.c reads object files and archives and merges input sections with the
 * same name; this file turns the result into a program.  docs/PORTS.md
 * describes the layout.  In short:
 *
 *   R    ELF header, program headers, .rodata
 *   RX   .text
 *   RW   .tdata .tbss, constructor arrays, .data.rel.ro, .got, .data, .bss
 *
 * Every segment starts on its own page of the file and of memory, none is
 * writable and executable.  Only sections that the entry point or a
 * constructor needs are written.
 *
 * Copyright (c) 2026 the MiniOS authors.  This file is part of the MiniOS port
 * of the Tiny C Compiler; you can redistribute it and/or modify it under the
 * terms of the GNU Lesser General Public License as published by the Free
 * Software Foundation, version 2.1 or later, see ../tcc/COPYING. */
#include "tcc.h"
#include <sys/stat.h>

#define PAGE 0x1000
#define BASE_ADDRESS 0x400000
#define SHF_RETAIN 0x200000             /* SHF_GNU_RETAIN */
#define ALIGN(v, a) (((v) + (a) - 1) & ~((addr_t)(a) - 1))

/* Sections of the program, in file order. */
enum {
    RODATA, TEXT, TDATA, TBSS, PREINIT, INIT, FINI, RELRO, GOT, DATA, BSS, OUTPUTS,
    DROPPED = OUTPUTS, STAB
};
static const struct {
    const char *name;
    int type, flags;
} kinds[OUTPUTS] = {
    { ".rodata", SHT_PROGBITS, SHF_ALLOC },
    { ".text", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR },
    { ".tdata", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE | SHF_TLS },
    { ".tbss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE | SHF_TLS },
    { ".preinit_array", SHT_PREINIT_ARRAY, SHF_ALLOC | SHF_WRITE },
    { ".init_array", SHT_INIT_ARRAY, SHF_ALLOC | SHF_WRITE },
    { ".fini_array", SHT_FINI_ARRAY, SHF_ALLOC | SHF_WRITE },
    { ".data.rel.ro", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE },
    { ".got", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE },
    { ".data", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE },
    { ".bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE },
};

typedef struct Output {
    addr_t addr, size;
    unsigned long offset;               /* in the file */
    int align, index;                   /* index: section header */
} Output;

typedef struct Link {
    TCCState *s1;
    unsigned char *kind;                /* per input section */
    int *order, nb_order;               /* input sections by output and priority */
    int *queue, nb_queue;               /* sections found reachable */
    Section *got;
    int *got_slot[2];                   /* per symbol: 1 + offset of the slot
                                         * with its address, thread offset */
    unsigned char *reported;            /* per symbol: undefined, said so */
    int nb_reported;
    Output out[OUTPUTS];
    addr_t base, tls_end;
    unsigned long headers;
} Link;

static ElfSym *symbol(Link *l, int index)
{
    return (ElfSym *)l->s1->symtab->data + index;
}
static int nb_symbols(Link *l)
{
    return l->s1->symtab->data_offset / sizeof(ElfSym);
}
static const char *symbol_name(Link *l, const ElfSym *sym)
{
    return (const char *)l->s1->symtab->link->data + sym->st_name;
}
static int prefix(const char *name, const char *start)
{
    size_t n = strlen(start);
    return !strncmp(name, start, n) && (!name[n] || name[n] == '.');
}

/* The input section that defines a symbol, NULL for none. */
static Section *section_of(Link *l, const ElfSym *sym)
{
    int n = sym->st_shndx;
    return n != SHN_UNDEF && n < SHN_LORESERVE ? l->s1->sections[n] : NULL;
}

/* __start_NAME and __stop_NAME are the bounds of the section NAME. */
static Section *bounds_section_of(Link *l, const char *name, int *stop)
{
    *stop = !strncmp(name, "__stop_", 7);
    if (!*stop && strncmp(name, "__start_", 8)) return NULL;
    name += *stop ? 7 : 8;
    for (int i = 1; i < l->s1->nb_sections; i++) {
        Section *s = l->s1->sections[i];
        if (s->sh_flags & SHF_ALLOC && !strcmp(s->name, name)) return s;
    }
    return NULL;
}

/* --- Reachable sections --------------------------------------------------- */
static int classify(Link *l, Section *s)
{
    int flags = s->sh_flags;
    if (!(flags & SHF_ALLOC)) return DROPPED;
    if (flags & SHF_EXECINSTR) {
        if (flags & SHF_WRITE) {
            TCCState *s1 = l->s1;
            tcc_error_noabort("section '%s' is writable and executable", s->name);
        }
        return TEXT;
    }
    if (flags & SHF_TLS) return s->sh_type == SHT_NOBITS ? TBSS : TDATA;
    if (s->sh_type == SHT_PREINIT_ARRAY) return PREINIT;
    if (s->sh_type == SHT_INIT_ARRAY) return INIT;
    if (s->sh_type == SHT_FINI_ARRAY) return FINI;
    if (s == l->got) return GOT;
    if (!(flags & SHF_WRITE)) return RODATA;
    if (s->sh_type == SHT_NOBITS) return BSS;
    return prefix(s->name, ".data.rel.ro") ? RELRO : DATA;
}
static void reach(Link *l, Section *s)
{
    if (!s || l->kind[s->sh_num] != DROPPED) return;
    l->kind[s->sh_num] = classify(l, s);
    if (l->kind[s->sh_num] != DROPPED) l->queue[l->nb_queue++] = s->sh_num;
}
static void reach_all(Link *l)
{
    TCCState *s1 = l->s1;
    int entry = find_elf_sym(s1->symtab, "_start"), stop;
    if (!entry || !section_of(l, symbol(l, entry)))
        tcc_error_noabort("no entry point: '_start' is not defined");
    else reach(l, section_of(l, symbol(l, entry)));
    for (int i = 1; i < s1->nb_sections; i++) {
        Section *s = s1->sections[i];
        if (!s->data_offset) continue;
        if (s->sh_flags & SHF_RETAIN || s->sh_type == SHT_PREINIT_ARRAY ||
            s->sh_type == SHT_INIT_ARRAY || s->sh_type == SHT_FINI_ARRAY)
            reach(l, s);
    }
    for (int i = 0; i < l->nb_queue; i++) {
        ElfW_Rel *rel;
        Section *sr = s1->sections[l->queue[i]]->reloc;
        if (sr) for_each_elem(sr, 0, rel, ElfW_Rel) {
            ElfSym *sym = symbol(l, ELFW(R_SYM)(rel->r_info));
            Section *s = section_of(l, sym);
            reach(l, s ? s : bounds_section_of(l, symbol_name(l, sym), &stop));
        }
    }
}

/* --- Relocations ----------------------------------------------------------- */
enum { ADDRESS, THREAD_OFFSET };

/* Which kind of .got slot a relocation needs, -1 for none. */
static int got_kind(int type)
{
    switch (type) {
#ifdef TCC_TARGET_I386
    case R_386_GOT32: case R_386_GOT32X: return ADDRESS;
    case R_386_TLS_IE: case R_386_TLS_GOTIE: return THREAD_OFFSET;
#else
    case R_X86_64_GOTPCREL: case R_X86_64_GOTPCRELX: case R_X86_64_REX_GOTPCRELX: return ADDRESS;
    case R_X86_64_GOTTPOFF: return THREAD_OFFSET;
#endif
    }
    return -1;
}

/* mov sym@GOTPCREL(%rip), reg -> lea sym(%rip), reg.  A symbol that is not
 * defined (weak, value 0) is out of reach of lea. */
static int relaxed(Link *l, Section *s, ElfW_Rel *rel)
{
#ifdef TCC_TARGET_X86_64
    unsigned char *p = s->data + rel->r_offset;
    if (rel->r_offset >= 2 && got_kind(ELFW(R_TYPE)(rel->r_info)) == ADDRESS && p[-2] == 0x8b &&
        (p[-1] & 0xc7) == 5 && section_of(l, symbol(l, ELFW(R_SYM)(rel->r_info))))
        return 1;
#endif
    return 0;
}

/* The function or object that contains a relocation, for messages. */
static const char *owner(Link *l, Section *s, addr_t offset)
{
    offset += s->sh_addr;               /* 0 before layout(), like symbols */
    for (int i = 1; i < nb_symbols(l); i++) {
        ElfSym *sym = symbol(l, i);
        int type = ELFW(ST_TYPE)(sym->st_info);
        if (sym->st_shndx == s->sh_num && (type == STT_FUNC || type == STT_OBJECT) &&
            offset >= sym->st_value && offset < sym->st_value + sym->st_size && sym->st_name)
            return symbol_name(l, sym);
    }
    return s->name;
}
static void undefined(Link *l, Section *s, ElfW_Rel *rel)
{
    TCCState *s1 = l->s1;
    int index = ELFW(R_SYM)(rel->r_info);
    if (l->reported[index]) return;
    l->reported[index] = 1;
    if (++l->nb_reported <= 20)
        tcc_error_noabort("undefined symbol '%s', used in '%s'", symbol_name(l, symbol(l, index)),
                          owner(l, s, rel->r_offset));
}

/* Symbols that the linker defines itself, if a program refers to them. */
static int provided(Link *l, const char *name, addr_t *value)
{
    static const struct { const char *name; signed char out, end; } table[] = {
        { "__ehdr_start", -1, 0 }, { "__executable_start", -1, 0 },
        { "etext", TEXT, 1 }, { "_etext", TEXT, 1 }, { "__etext", TEXT, 1 },
        { "edata", DATA, 1 }, { "_edata", DATA, 1 }, { "__bss_start", BSS, 0 },
        { "end", BSS, 1 }, { "_end", BSS, 1 },
        { "__preinit_array_start", PREINIT, 0 }, { "__preinit_array_end", PREINIT, 1 },
        { "__init_array_start", INIT, 0 }, { "__init_array_end", INIT, 1 },
        { "__fini_array_start", FINI, 0 }, { "__fini_array_end", FINI, 1 },
        { "_GLOBAL_OFFSET_TABLE_", GOT, 0 },
    };
    int stop;
    Section *s;
    for (int i = 0; i < countof(table); i++) {
        if (strcmp(name, table[i].name)) continue;
        *value = table[i].out < 0 ? l->base
            : l->out[table[i].out].addr + (table[i].end ? l->out[table[i].out].size : 0);
        return 1;
    }
    s = bounds_section_of(l, name, &stop);
    if (!s) return 0;
    *value = s->sh_addr + (stop ? s->data_offset : 0);
    return 1;
}

/* Creates the slots of .got and reports undefined symbols. */
static void scan_relocations(Link *l)
{
    for (int i = 0; i < l->nb_queue; i++) {
        Section *s = l->s1->sections[l->queue[i]], *sr = s->reloc;
        ElfW_Rel *rel;
        if (sr) for_each_elem(sr, 0, rel, ElfW_Rel) {
            int index = ELFW(R_SYM)(rel->r_info), kind = got_kind(ELFW(R_TYPE)(rel->r_info));
            ElfSym *sym = symbol(l, index);
            addr_t unused;
            if (index && sym->st_shndx == SHN_UNDEF && ELFW(ST_BIND)(sym->st_info) != STB_WEAK &&
                !provided(l, symbol_name(l, sym), &unused))
                undefined(l, s, rel);
            if (kind >= 0 && !l->got_slot[kind][index] && !relaxed(l, s, rel))
                l->got_slot[kind][index] = 1 + section_add(l->got, PTR_SIZE, PTR_SIZE);
        }
    }
}

#ifdef TCC_TARGET_X86_64
static void out_of_range(Link *l, Section *s, ElfW_Rel *rel)
{
    TCCState *s1 = l->s1;
    ElfSym *sym = symbol(l, ELFW(R_SYM)(rel->r_info));
    tcc_error_noabort("'%s' is too far away from '%s'", symbol_name(l, sym),
                      owner(l, s, rel->r_offset));
}
#endif

/* Applies one relocation.  S and slot are addresses; S - tls_end is the
 * (negative) offset from the thread pointer. */
static void apply(Link *l, Section *s, ElfW_Rel *rel, addr_t S, const addr_t slot[2])
{
    TCCState *s1 = l->s1;
    unsigned char *p = s->data + rel->r_offset;
    addr_t P = s->sh_addr + rel->r_offset, G = l->got->sh_addr;
    int type = ELFW(R_TYPE)(rel->r_info);
#ifdef TCC_TARGET_I386
    switch (type) {
    case R_386_NONE: return;
    case R_386_32: add32le(p, S); return;
    case R_386_PC32: case R_386_PLT32: add32le(p, S - P); return;
    case R_386_16: write16le(p, read16le(p) + S); return;
    case R_386_PC16: write16le(p, read16le(p) + S - P); return;
    case R_386_8: *p += S; return;
    case R_386_PC8: *p += S - P; return;
    case R_386_GOTPC: add32le(p, G - P); return;
    case R_386_GOTOFF: add32le(p, S - G); return;
    case R_386_GOT32: add32le(p, slot[ADDRESS] - G); return;
    case R_386_GOT32X:                  /* absolute if there is no base register */
        add32le(p, slot[ADDRESS] - ((p[-1] & 0xc7) == 5 ? 0 : G));
        return;
    case R_386_TLS_LE: add32le(p, S - l->tls_end); return;
    case R_386_TLS_LE_32: add32le(p, l->tls_end - S); return;
    case R_386_TLS_IE: add32le(p, slot[THREAD_OFFSET]); return;
    case R_386_TLS_GOTIE: add32le(p, slot[THREAD_OFFSET] - G); return;
    }
#else
    int64_t v;
    S += rel->r_addend;
    switch (type) {
    case R_X86_64_NONE: return;
    case R_X86_64_64: add64le(p, S); return;
    case R_X86_64_PC64: add64le(p, S - P); return;
    case R_X86_64_GOTOFF64: add64le(p, S - G); return;
    case R_X86_64_TPOFF64: add64le(p, S - l->tls_end); return;
    case R_X86_64_16: write16le(p, read16le(p) + S); return;
    case R_X86_64_PC16: write16le(p, read16le(p) + S - P); return;
    case R_X86_64_8: *p += S; return;
    case R_X86_64_PC8: *p += S - P; return;
    case R_X86_64_32:
        S += read32le(p);
        if (S >> 32) out_of_range(l, s, rel);
        write32le(p, S);
        return;
    case R_X86_64_32S: v = S; break;
    case R_X86_64_PC32: case R_X86_64_PLT32: v = S - P; break;
    case R_X86_64_GOTPCREL: case R_X86_64_GOTPCRELX: case R_X86_64_REX_GOTPCRELX:
        if (relaxed(l, s, rel)) p[-2] = 0x8d, v = S - P;
        else v = slot[ADDRESS] + rel->r_addend - P;
        break;
    case R_X86_64_GOTPC32: v = G + rel->r_addend - P; break;
    case R_X86_64_GOTTPOFF: v = slot[THREAD_OFFSET] + rel->r_addend - P; break;
    case R_X86_64_TPOFF32: v = S - l->tls_end; break;
    default: goto unknown;
    }
    v += (int32_t)read32le(p);
    if (v != (int32_t)v) out_of_range(l, s, rel);
    write32le(p, v);
    return;
unknown:
#endif
    tcc_error_noabort("'%s' has a relocation of type %d; compile it without -fPIC",
                      owner(l, s, rel->r_offset), type);
}

static void put_pointer(unsigned char *p, addr_t value)
{
#if PTR_SIZE == 8
    write64le(p, value);
#else
    write32le(p, value);
#endif
}
static void relocate_all(Link *l)
{
    TCCState *s1 = l->s1;
    for (int i = 1; i < s1->nb_sections; i++) {
        Section *s = s1->sections[i], *sr = s->reloc;
        ElfW_Rel *rel;
        if (l->kind[i] != DROPPED && sr) for_each_elem(sr, 0, rel, ElfW_Rel) {
            int index = ELFW(R_SYM)(rel->r_info);
            ElfSym *sym = symbol(l, index);
            Section *target = section_of(l, sym);
            /* debugging entries of functions that are not in the program */
            if (l->kind[i] == STAB && target && l->kind[target->sh_num] == DROPPED) continue;
            addr_t slot[2] = { 0, 0 };
            for (int k = ADDRESS; k <= THREAD_OFFSET; k++) {
                int offset = l->got_slot[k][index] - 1;
                if (offset < 0) continue;
                slot[k] = l->got->sh_addr + offset;
                put_pointer(l->got->data + offset, k ? sym->st_value - l->tls_end : sym->st_value);
            }
            apply(l, s, rel, sym->st_value, slot);
        }
    }
}

/* --- Layout ----------------------------------------------------------------- */
/* .init_array.00100 runs before .init_array.00200 before .init_array. */
static long priority(const Section *s)
{
    const char *dot = strrchr(s->name + 1, '.');
    return dot ? strtol(dot + 1, NULL, 10) : 65536;
}
static void sort_sections(Link *l)
{
    TCCState *s1 = l->s1;
    for (int kind = 0; kind < OUTPUTS; kind++) {
        int first = l->nb_order;
        for (int i = 1; i < s1->nb_sections; i++) {
            int n = l->nb_order;
            if (l->kind[i] != kind) continue;
            if (kind == PREINIT || kind == INIT || kind == FINI)
                while (n > first && priority(s1->sections[l->order[n - 1]]) > priority(s1->sections[i]))
                    l->order[n] = l->order[n - 1], n--;
            l->order[n] = i;
            l->nb_order++;
        }
    }
}
static void layout(Link *l)
{
    TCCState *s1 = l->s1;
    addr_t addr = l->base + l->headers, tls_align;
    unsigned long offset = l->headers;
    int next = 0;
    for (int kind = 0; kind < OUTPUTS; kind++) {
        Output *o = &l->out[kind];
        int first = next;
        addr_t size = 0;
        o->align = 1;
        for (; next < l->nb_order && l->kind[l->order[next]] == kind; next++) {
            Section *s = s1->sections[l->order[next]];
            if (s->sh_addralign > o->align) o->align = s->sh_addralign;
        }
        if (kind == TEXT || kind == TDATA) {        /* a new segment */
            addr = ALIGN(addr, PAGE);
            offset = ALIGN(offset, PAGE);
        }
        o->addr = ALIGN(addr, o->align);
        for (int i = first; i < next; i++) {
            Section *s = s1->sections[l->order[i]];
            size = ALIGN(size, s->sh_addralign);
            s->sh_addr = o->addr + size;
            size += s->data_offset;
        }
        o->size = size;
        o->offset = offset + (o->addr - addr);
        if (kind == TBSS) continue;                 /* only in the TLS segment */
        if (kinds[kind].type != SHT_NOBITS) offset = o->offset + size;
        addr = o->addr + size;
    }
    /* The thread pointer is behind the block, which ends aligned. */
    tls_align = l->out[TBSS].align > l->out[TDATA].align ? l->out[TBSS].align : l->out[TDATA].align;
    l->tls_end = l->out[TBSS].addr + l->out[TBSS].size;
    l->tls_end += (l->out[TDATA].addr - l->tls_end) & (tls_align - 1);
}
static void define_symbols(Link *l)
{
    for (int i = 1; i < nb_symbols(l); i++) {
        ElfSym *sym = symbol(l, i);
        Section *s = section_of(l, sym);
        if (s) sym->st_value += s->sh_addr;
        else if (sym->st_shndx == SHN_UNDEF && sym->st_name) {
            sym->st_value = 0;
            if (provided(l, symbol_name(l, sym), &sym->st_value)) sym->st_shndx = SHN_ABS;
        }
    }
}

/* --- The file ---------------------------------------------------------------- */
static void put(CString *file, const void *data, unsigned long size, int align)
{
    while (file->size & (align - 1)) cstr_ccat(file, 0);
    if (size) cstr_cat(file, data, size);
}
static int put_name(CString *names, const char *name)
{
    int offset = names->size;
    cstr_cat(names, name, strlen(name) + 1);
    return offset;
}
static void put_header(CString *table, int name, int type, int flags, addr_t addr,
                       unsigned long offset, addr_t size, int link, int info, int align, int entry)
{
    ElfW(Shdr) h = { 0 };
    h.sh_name = name;
    h.sh_type = type;
    h.sh_flags = flags;
    h.sh_addr = addr;
    h.sh_offset = offset;
    h.sh_size = size;
    h.sh_link = link;
    h.sh_info = info;
    h.sh_addralign = align;
    h.sh_entsize = entry;
    cstr_cat(table, (char *)&h, sizeof(h));
}

/* Named symbols of the sections in the program, local ones first. */
static int put_symbols(Link *l, CString *table, CString *names)
{
    ElfSym out = { 0 };
    int locals = 0;
    cstr_cat(table, (char *)&out, sizeof(out));
    put_name(names, "");
    for (int global = 0; global < 2; global++) {
        for (int i = 1; i < nb_symbols(l); i++) {
            ElfSym *sym = symbol(l, i);
            Section *s = section_of(l, sym);
            const char *name = symbol_name(l, sym);
            int kind = s ? l->kind[s->sh_num] : 0;
            if ((ELFW(ST_BIND)(sym->st_info) != STB_LOCAL) != global || !*name) continue;
            if (sym->st_shndx == SHN_UNDEF || (s && kind >= OUTPUTS)) continue;
            if (!global && (name[0] == '.' || (name[0] == 'L' && name[1] == '.'))) continue;
            out = *sym;
            out.st_name = put_name(names, name);
            out.st_other = ELFW(ST_VISIBILITY)(sym->st_other);
            if (s) out.st_shndx = l->out[kind].index;
            if (ELFW(ST_TYPE)(sym->st_info) == STT_TLS) out.st_value -= l->out[TDATA].addr;
            cstr_cat(table, (char *)&out, sizeof(out));
        }
        if (!global) locals = table->size / sizeof(ElfSym);
    }
    return locals;
}
static void put_segment(ElfW(Phdr) *h, int type, int flags, const Output *first, const Output *last,
                        const Output *data_end, int align)
{
    h->p_type = type;
    h->p_flags = flags;
    h->p_offset = first->offset;
    h->p_vaddr = h->p_paddr = first->addr;
    h->p_filesz = data_end->offset + data_end->size - first->offset;
    h->p_memsz = last->addr + last->size - first->addr;
    h->p_align = align;
}
/* The old file may be a running program: write a new one.  Not for devices. */
ST_FUNC void minios_unlink(const char *name)
{
    struct stat st;
    if (!lstat(name, &st) && S_ISREG(st.st_mode)) unlink(name);
}
static int write_file(const char *name, const CString *file)
{
    int fd, done = 0, size = file->size;
    minios_unlink(name);
    fd = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0777);
    if (fd < 0) return -1;
    while (done < size) {
        ssize_t n = write(fd, (char *)file->data + done, size - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int error = n ? errno : EIO;
            close(fd);
            minios_unlink(name);
            errno = error;
            return -1;
        }
        done += n;
    }
    return close(fd);
}
static void produce(Link *l, const char *filename)
{
    TCCState *s1 = l->s1;
    CString file, headers, names, symtab, strtab;
    ElfW(Ehdr) *eh;
    ElfW(Phdr) *ph;
    Output start = { l->base, 0, 0, 1, 0 };
    int nb_headers = 1, nb_segments = 0, next = 0;

    cstr_new(&file), cstr_new(&headers), cstr_new(&names);
    cstr_new(&symtab), cstr_new(&strtab);
    put_name(&names, "");
    put_header(&headers, 0, SHT_NULL, 0, 0, 0, 0, 0, 0, 0, 0);
    while (file.size < l->headers) cstr_ccat(&file, 0);

    for (int kind = 0; kind < OUTPUTS; kind++) {
        Output *o = &l->out[kind];
        if (!o->size) continue;
        o->index = nb_headers++;
        put_header(&headers, put_name(&names, kinds[kind].name), kinds[kind].type, kinds[kind].flags,
                   o->addr, o->offset, o->size, 0, 0, o->align, 0);
        for (; next < l->nb_order && l->kind[l->order[next]] <= kind; next++) {
            Section *s = s1->sections[l->order[next]];
            if (l->kind[s->sh_num] < kind || kinds[kind].type == SHT_NOBITS) continue;
            while (file.size < o->offset + (s->sh_addr - o->addr)) cstr_ccat(&file, 0);
            if (s->sh_type == SHT_NOBITS)           /* zeros in a read-only section */
                for (unsigned long i = 0; i < s->data_offset; i++) cstr_ccat(&file, 0);
            else put(&file, s->data, s->data_offset, 1);
        }
    }
    if (!s1->strip) {
        int locals = put_symbols(l, &symtab, &strtab);
        put(&file, symtab.data, symtab.size, PTR_SIZE);
        put_header(&headers, put_name(&names, ".symtab"), SHT_SYMTAB, 0, 0, file.size - symtab.size,
                   symtab.size, nb_headers + 1, locals, PTR_SIZE, sizeof(ElfSym));
        put_header(&headers, put_name(&names, ".strtab"), SHT_STRTAB, 0, 0, file.size, strtab.size,
                   0, 0, 1, 0);
        put(&file, strtab.data, strtab.size, 1);
        nb_headers += 2;
        if (stab_section) {
            Section *str = stab_section->link;
            put(&file, stab_section->data, stab_section->data_offset, 4);
            put_header(&headers, put_name(&names, ".stab"), SHT_PROGBITS, 0, 0,
                       file.size - stab_section->data_offset, stab_section->data_offset,
                       nb_headers + 1, 0, 4, sizeof(Stab_Sym));
            put_header(&headers, put_name(&names, ".stabstr"), SHT_STRTAB, 0, 0, file.size,
                       str->data_offset, 0, 0, 1, 0);
            put(&file, str->data, str->data_offset, 1);
            nb_headers += 2;
        }
    }
    put_header(&headers, put_name(&names, ".shstrtab"), SHT_STRTAB, 0, 0, file.size, names.size,
               0, 0, 1, 0);
    put(&file, names.data, names.size, 1);
    put(&file, headers.data, headers.size, PTR_SIZE);

    eh = file.data;
    ph = (ElfW(Phdr) *)(eh + 1);
    memcpy(eh->e_ident, ELFMAG, 4);
    eh->e_ident[EI_CLASS] = ELFCLASSW;
    eh->e_ident[EI_DATA] = ELFDATA2LSB;
    eh->e_ident[EI_VERSION] = EV_CURRENT;
    eh->e_type = ET_EXEC;
    eh->e_machine = EM_TCC_TARGET;
    eh->e_version = EV_CURRENT;
    eh->e_entry = symbol(l, find_elf_sym(s1->symtab, "_start"))->st_value;
    eh->e_phoff = sizeof(*eh);
    eh->e_shoff = file.size - headers.size;
    eh->e_ehsize = sizeof(*eh);
    eh->e_phentsize = sizeof(*ph);
    eh->e_shentsize = sizeof(ElfW(Shdr));
    eh->e_shnum = nb_headers + 1;
    eh->e_shstrndx = nb_headers;

    put_segment(&ph[nb_segments++], PT_LOAD, PF_R, &start, &l->out[RODATA], &l->out[RODATA], PAGE);
    put_segment(&ph[nb_segments++], PT_LOAD, PF_R | PF_X, &l->out[TEXT], &l->out[TEXT],
                &l->out[TEXT], PAGE);
    if (l->out[BSS].addr + l->out[BSS].size > l->out[TDATA].addr)
        put_segment(&ph[nb_segments++], PT_LOAD, PF_R | PF_W, &l->out[TDATA], &l->out[BSS],
                    &l->out[DATA], PAGE);
    if (l->out[TDATA].size + l->out[TBSS].size) {
        ElfW(Phdr) *tls = &ph[nb_segments++];
        int align = l->out[TDATA].align > l->out[TBSS].align ? l->out[TDATA].align : l->out[TBSS].align;
        put_segment(tls, PT_TLS, PF_R, &l->out[TDATA], &l->out[TBSS], &l->out[TDATA], align);
    }
    ph[nb_segments].p_type = PT_GNU_STACK;
    ph[nb_segments].p_flags = PF_R | PF_W;
    ph[nb_segments++].p_align = 16;
    eh->e_phnum = nb_segments;

    if (s1->verbose) printf("<- %s\n", filename);
    if (write_file(filename, &file) < 0)
        tcc_error_noabort("could not write '%s': %s", filename, strerror(errno));
    cstr_free(&file), cstr_free(&headers), cstr_free(&names);
    cstr_free(&symtab), cstr_free(&strtab);
}

ST_FUNC int minios_output_file(TCCState *s1, const char *filename)
{
    Link link = { s1 }, *l = &link;
    ElfSym *sym;
    int count;

    s1->nb_errors = 0;
    if (s1->output_format != TCC_OUTPUT_FORMAT_ELF)
        tcc_error_noabort("only ELF executables can be written");
    tcc_add_runtime(s1);
    if (s1->nb_errors) return -1;
    for_each_elem(symtab_section, 1, sym, ElfSym) {
        if (sym->st_shndx != SHN_COMMON) continue;
        sym->st_value = section_add(bss_section, sym->st_size, sym->st_value);
        sym->st_shndx = bss_section->sh_num;
    }

    l->base = s1->has_text_addr ? s1->text_addr & -PAGE : BASE_ADDRESS;
    l->headers = sizeof(ElfW(Ehdr)) + 5 * sizeof(ElfW(Phdr));
    l->got = new_section(s1, ".got", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE);
    count = nb_symbols(l);
    l->got_slot[0] = tcc_mallocz(count * sizeof(int));
    l->got_slot[1] = tcc_mallocz(count * sizeof(int));
    l->reported = tcc_mallocz(count);
    l->kind = tcc_malloc(s1->nb_sections);
    memset(l->kind, DROPPED, s1->nb_sections);
    l->order = tcc_malloc(s1->nb_sections * sizeof(int));
    l->queue = tcc_malloc(s1->nb_sections * sizeof(int));

    reach_all(l);
    scan_relocations(l);
    if (l->got->data_offset) reach(l, l->got);
    if (stab_section) l->kind[stab_section->sh_num] = STAB;
    if (!s1->nb_errors) {
        sort_sections(l);
        layout(l);
        define_symbols(l);
        relocate_all(l);
    }
    if (!s1->nb_errors) produce(l, filename);

    tcc_free(l->got_slot[0]);
    tcc_free(l->got_slot[1]);
    tcc_free(l->reported);
    tcc_free(l->kind);
    tcc_free(l->order);
    tcc_free(l->queue);
    return s1->nb_errors ? -1 : 0;
}
