; i686 entry: Multiboot 1/2 and PVH loaders start us in 32-bit protected mode
; with paging off.  Build PAE page tables (identity + higher half, 2 MiB
; pages), turn on NX/WP/PGE and jump to kmain(magic, info) at 0xC0000000+.
bits 32

KERNEL_BASE equ 0xC0000000
MB1_MAGIC equ 0x1BADB002
MB1_FLAGS equ 0x00000003            ; page-aligned modules, memory map
MB2_MAGIC equ 0xE85250D6
PVH_MAGIC equ 0x336EC578            ; passed to kmain for PVH starts
DIRECT_MAP_PDES equ 384             ; 768 MiB

extern kmain
extern __bss_start
extern __bss_end
global _start
global boot_stack
global boot_stack_top
global boot_pdpt
global boot_pd_kernel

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

section .boot.text progbits alloc exec nowrite align=16
_start_pvh:
    mov eax, PVH_MAGIC
_start:
    cli
    cld
    mov esi, eax                    ; loader magic
    mov edi, ebx                    ; loader information
    mov esp, boot_stack_top - KERNEL_BASE

    ; The loader should have cleared .bss; do not rely on it.  (The stack is
    ; part of .bss, so nothing can be saved there across this.)
    mov ebp, edi
    mov edi, __bss_start - KERNEL_BASE
    mov ecx, __bss_end - KERNEL_BASE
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
    mov eax, 1
    cpuid
    test edx, 1 << 6                ; PAE
    jz .too_old

    ; PDPT: [0] identity for this code, [3] the kernel gigabyte.
    mov eax, boot_pd_low - KERNEL_BASE
    or eax, 1
    mov [boot_pdpt - KERNEL_BASE], eax
    mov eax, boot_pd_kernel - KERNEL_BASE
    or eax, 1
    mov [boot_pdpt - KERNEL_BASE + 24], eax

    mov eax, 0x83                   ; present, writable, 2 MiB
    xor ebx, ebx
.fill:
    mov [boot_pd_low - KERNEL_BASE + ebx * 8], eax
    cmp ebx, DIRECT_MAP_PDES
    jae .next
    mov [boot_pd_kernel - KERNEL_BASE + ebx * 8], eax
.next:
    add eax, 0x200000
    inc ebx
    cmp ebx, 512
    jb .fill

    mov eax, cr4
    or eax, 1 << 5                  ; PAE
    mov cr4, eax
    mov eax, boot_pdpt - KERNEL_BASE
    mov cr3, eax

    ; NX needs EFER.NXE, or the bit is reserved and faults.
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb .no_nx
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 20
    jz .no_nx
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 11
    wrmsr
.no_nx:
    mov eax, cr0
    or eax, 0x80010000              ; paging, write protect
    mov cr0, eax
    mov eax, high_entry
    jmp eax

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

section .boot.data progbits alloc noexec nowrite align=4
old_cpu_message:
    db "MiniOS needs a CPU with PAE (Pentium Pro or newer).", 0

section .text
high_entry:
    mov esp, boot_stack_top
    xor ebp, ebp                    ; end of the frame chain for backtraces
    push edi
    push esi
    call kmain
.stop:
    cli
    hlt
    jmp .stop

section .bss nobits alloc noexec write align=4096
boot_pdpt:
    resb 4096
boot_pd_low:
    resb 4096
boot_pd_kernel:
    resb 4096
boot_stack:
    resb 16384
boot_stack_top:
