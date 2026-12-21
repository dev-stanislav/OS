/* x86_64 kernel image.
 *
 * The boot code (Multiboot headers, 32-bit entry, switch to long mode) is
 * linked at its physical address, 1 MiB; everything else runs in the higher
 * half at physical + 0xFFFFFFFF80000000.  Loaders use the physical addresses
 * (p_paddr), which survive the conversion to a 32-bit ELF container.
 *
 * .ksyms comes after every other loaded section: the symbol table is produced
 * from a first link, and adding it must not move any code. */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

KERNEL_BASE = 0xFFFFFFFF80000000;

PHDRS
{
    boot PT_LOAD FLAGS(5);
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
    ksyms PT_LOAD FLAGS(4);
    note PT_NOTE FLAGS(4);
}

SECTIONS
{
    . = 0x00100000;
    __kernel_phys_start = .;
    .boot : {
        KEEP(*(.multiboot))
        *(.boot.text)
        *(.boot.data)
    } :boot
    .note.Xen : { KEEP(*(.note.Xen)) } :boot :note

    . = ALIGN(4096);
    . += KERNEL_BASE;
    .text : AT(ADDR(.text) - KERNEL_BASE) {
        __text_start = .;
        *(.text .text.*)
        __text_end = .;
    } :text

    . = ALIGN(4096);
    .rodata : AT(ADDR(.rodata) - KERNEL_BASE) {
        __rodata_start = .;
        *(.rodata .rodata.*)
    } :rodata
    .extable : AT(ADDR(.extable) - KERNEL_BASE) {
        . = ALIGN(8);
        __extable_start = .;
        KEEP(*(.extable))
        __extable_end = .;
    } :rodata
    .initcall : AT(ADDR(.initcall) - KERNEL_BASE) {
        . = ALIGN(8);
        __initcall_start = .;
        KEEP(*(.initcall.0))
        __initcall1_start = .;
        KEEP(*(.initcall.1))
        __initcall2_start = .;
        KEEP(*(.initcall.2))
        __initcall3_start = .;
        KEEP(*(.initcall.3))
        __initcall4_start = .;
        KEEP(*(.initcall.4))
        __initcall5_start = .;
        KEEP(*(.initcall.5))
        __initcall_end = .;
    } :rodata
    .ktest : AT(ADDR(.ktest) - KERNEL_BASE) {
        . = ALIGN(8);
        __ktest_start = .;
        KEEP(*(.ktest))
        __ktest_end = .;
    } :rodata

    . = ALIGN(4096);
    __rodata_end = .;
    .data : AT(ADDR(.data) - KERNEL_BASE) {
        __data_start = .;
        *(.data .data.*)
    } :data
    .bss : AT(ADDR(.bss) - KERNEL_BASE) {
        . = ALIGN(16);
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4096);
        __bss_end = .;
    } :data

    .ksyms ALIGN(4096) : AT(ADDR(.ksyms) - KERNEL_BASE) {
        __ksyms_start = .;
        KEEP(*(.ksyms))
    } :ksyms
    . = ALIGN(4096);
    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note.GNU-stack) *(.eh_frame*) *(.note.gnu.*) }
}
