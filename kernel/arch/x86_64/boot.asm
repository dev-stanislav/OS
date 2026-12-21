; x86_64 entry: Multiboot 1/2 and PVH loaders start us in 32-bit protected
; mode with paging off (also under UEFI: GRUB leaves boot services first).
; Build 4-level tables with 2 MiB pages, enter long mode and jump to
; kmain(magic, info) in the top 2 GiB.
;
;   PML4[0], PML4[256] -> boot_pdpt_low: 4 page directories = first 4 GiB
;   PML4[511]          -> boot_pdpt_high[510] -> the first directory again
; so the kernel image window is an alias of the start of the direct map and
; both get the same W^X permissions later.

KERNEL_BASE equ 0xFFFFFFFF80000000
MB1_MAGIC equ 0x1BADB002
MB1_FLAGS equ 0x00000003            ; page-aligned modules, memory map
MB2_MAGIC equ 0xE85250D6
PVH_MAGIC equ 0x336EC578            ; passed to kmain for PVH starts

extern kmain
extern __bss_start
extern __bss_end
global _start
global boot_stack
global boot_stack_top
global boot_pml4
global boot_pdpt_low

section .multiboot progbits alloc noexec nowrite align=8
mb1_header:
    dd MB1_MAGIC, MB1_FLAGS, -(MB1_MAGIC + MB1_FLAGS)
align 8
mb2_header:
    dd MB2_MAGIC, 0, mb2_end - mb2_header
    dd -(MB2_MAGIC + (mb2_end - mb2_header))
align 8
    dw 5, 1                         ; framebuffer, optional
    dd 20
    dd 1280, 800, 32
align 8
    dw 6, 0                         ; modules on page boundaries
    dd 8
align 8
    dw 0, 0
    dd 8
mb2_end:

; XEN_ELFNOTE_PHYS32_ENTRY: lets QEMU and other PVH loaders start the kernel.
section .note.Xen progbits alloc noexec nowrite align=4
    dd 4, 4, 18
    db "Xen", 0
    dd _start_pvh

%define PHYS(sym) ((sym) - KERNEL_BASE)

section .boot.text progbits alloc exec nowrite align=16
bits 32
_start_pvh:
    mov eax, PVH_MAGIC
_start:
    cli
    cld
    mov esi, eax                    ; loader magic
    mov edi, ebx                    ; loader information
    mov esp, PHYS(boot_stack_top)

    ; The loader should have cleared .bss; do not rely on it.  (The stack is
    ; part of .bss, so nothing can be saved there across this.)
    mov ebp, edi
    mov edi, PHYS(__bss_start)
    mov ecx, PHYS(__bss_end)
    sub ecx, edi
    shr ecx, 2
    xor eax, eax
    rep stosd
    mov edi, ebp

    ; CPUID present?  (EFLAGS.ID can be toggled)
    pushfd
    pop eax
    mov ecx, eax
    xor eax, 1 << 21
    push eax
    popfd
    pushfd
    pop eax
    xor eax, ecx
    test eax, 1 << 21
    jz .too_old
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb .too_old
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29               ; long mode
    jz .too_old
    mov ebp, edx                    ; remember NX (bit 20)

    mov eax, PHYS(boot_pdpt_low)
    or eax, 3
    mov [PHYS(boot_pml4)], eax
    mov [PHYS(boot_pml4) + 256 * 8], eax
    mov eax, PHYS(boot_pdpt_high)
    or eax, 3
    mov [PHYS(boot_pml4) + 511 * 8], eax
    mov eax, PHYS(boot_pd)
    or eax, 3
    mov [PHYS(boot_pdpt_high) + 510 * 8], eax
    xor ebx, ebx
.pdpt:
    mov [PHYS(boot_pdpt_low) + ebx * 8], eax
    add eax, 4096
    inc ebx
    cmp ebx, 4
    jb .pdpt

    xor ebx, ebx                    ; 2048 entries of 2 MiB: 4 GiB
.fill:
    mov eax, ebx
    shl eax, 21
    or eax, 0x83                    ; present, writable, 2 MiB
    mov [PHYS(boot_pd) + ebx * 8], eax
    mov eax, ebx
    shr eax, 11
    mov [PHYS(boot_pd) + ebx * 8 + 4], eax
    inc ebx
    cmp ebx, 2048
    jb .fill

    mov eax, cr4
    or eax, 1 << 5                  ; PAE
    mov cr4, eax
    mov eax, PHYS(boot_pml4)
    mov cr3, eax
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8                  ; long mode
    test ebp, 1 << 20
    jz .no_nx
    or eax, 1 << 11
.no_nx:
    wrmsr
    mov eax, cr0
    or eax, 0x80010000              ; paging, write protect
    mov cr0, eax
    lgdt [boot_gdt_pointer]
    jmp 0x08:.long

.too_old:
    mov esi, old_cpu_message
    mov edi, 0xB8000
.print:
    lodsb
    test al, al
    jz .halt
    mov dx, 0x3F8
    out dx, al
    mov ah, 0x4F
    stosw
    jmp .print
.halt:
    hlt
    jmp .halt

bits 64
.long:
    mov rax, high_entry
    jmp rax

section .boot.data progbits alloc noexec nowrite align=8
boot_gdt:
    dq 0
    dq 0x00209B0000000000           ; 64-bit code (accessed bit preset:
    dq 0x0000930000000000           ; data         the table is read-only)
boot_gdt_pointer:
    dw $ - boot_gdt - 1
    dd boot_gdt
old_cpu_message:
    db "This MiniOS build needs a 64-bit CPU; use the i686 image.", 0

section .text
high_entry:
    mov ax, 0x10
    mov ss, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov rsp, boot_stack_top
    xor ebp, ebp                    ; end of the frame chain for backtraces
    mov eax, esi                    ; zero-extend both arguments
    mov ecx, edi
    mov rdi, rax
    mov rsi, rcx
    call kmain
.stop:
    cli
    hlt
    jmp .stop

section .bss nobits alloc noexec write align=4096
boot_pml4:
    resb 4096
boot_pdpt_low:
    resb 4096
boot_pdpt_high:
    resb 4096
boot_pd:
    resb 4096 * 4
boot_stack:
    resb 16384
boot_stack_top:
