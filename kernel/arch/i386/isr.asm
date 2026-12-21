; Interrupt entry and exit, context switch.  The register layout pushed here
; is struct trapframe in <arch/thread.h>.
bits 32

extern trap_dispatch
extern thread_bootstrap
extern trap_user_return
extern smap_enabled
global isr_table
global trap_return
global arch_switch
global arch_thread_entry
global arch_user_start

section .text

; The CPU pushes an error code only for these exceptions; the others get a
; zero so that every frame looks the same.
%macro ISR 1
isr_%1:
%if %1 != 8 && (%1 < 10 || %1 > 14) && %1 != 17 && %1 != 21 && %1 != 29 && %1 != 30
    push dword 0
%endif
    push dword %1
    jmp isr_common
%endmacro

%assign vector 0
%rep 256
ISR vector
%assign vector vector + 1
%endrep

isr_common:
    pusha
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    cld
    cmp byte [smap_enabled], 0
    je .dispatch
    clac                            ; a user-set AC flag must not open SMAP
.dispatch:
    mov eax, esp
    push eax
    call trap_dispatch
    add esp, 4
trap_return:
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8                      ; vector, error code
    iret

; void arch_user_start(struct trapframe *frame, const struct trapframe *src)
; Enter user mode for the first time: `frame` is the top of the kernel stack,
; so the stack pointer moves there before the registers are copied in.
arch_user_start:
    mov edi, [esp + 4]
    mov esi, [esp + 8]
    mov esp, edi
    mov ecx, 19                     ; sizeof(struct trapframe) / 4
    cld
    rep movsd
    push esp
    call trap_user_return
    add esp, 4
    jmp trap_return

; void arch_switch(struct arch_thread *prev, struct arch_thread *next)
; Saves the callee-saved registers on prev's stack and resumes next.
arch_switch:
    mov eax, [esp + 4]
    mov edx, [esp + 8]
    push ebp
    push ebx
    push esi
    push edi
    mov [eax], esp
    mov esp, [edx]
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

; First code of a new thread: its stack was prepared with fn in ebx and the
; argument in esi.
arch_thread_entry:
    xor ebp, ebp
    push esi
    push ebx
    call thread_bootstrap
    ud2

section .rodata
align 4
isr_table:
%assign vector 0
%rep 256
    dd isr_ %+ vector
%assign vector vector + 1
%endrep
