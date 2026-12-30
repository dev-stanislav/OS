; Interrupt entry and exit, context switch.  The register layout pushed here
; is struct trapframe in <arch/thread.h>.
bits 64
default rel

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
    push 0
%endif
    push %1
    jmp isr_common
%endmacro

%assign vector 0
%rep 256
ISR vector
%assign vector vector + 1
%endrep

; SYSCALL saves RIP and flags but does not switch stacks. FMASK disables
; interrupts and single stepping until a full interrupt frame is in place.
; MiniOS has one CPU. No user memory is touched on the entry path.
extern x64_syscall_stack
global x64_syscall_entry
x64_syscall_entry:
    mov [saved_user_sp], rsp
    mov rsp, [x64_syscall_stack]
    push qword 0x1b                 ; SEL_UDATA
    push qword [saved_user_sp]
    push r11
    push qword 0x23                 ; SEL_UCODE
    push rcx
    push qword 0
    push qword 256                  ; VEC_LINUX64

isr_common:
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    cld
    cmp byte [smap_enabled], 0
    je .dispatch
    clac                            ; a user-set AC flag must not open SMAP
.dispatch:
    mov rdi, rsp
    call trap_dispatch
trap_return:
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    add rsp, 16                     ; vector, error code
    iretq

; void arch_user_start(struct trapframe *frame, const struct trapframe *src)
; Enter user mode for the first time: `frame` is the top of the kernel stack,
; so the stack pointer moves there before the registers are copied in.
arch_user_start:
    mov rsp, rdi
    mov rdx, rdi
    mov ecx, 22                     ; sizeof(struct trapframe) / 8
    cld
    rep movsq
    mov rdi, rdx
    call trap_user_return
    jmp trap_return

; void arch_switch(struct arch_thread *prev, struct arch_thread *next)
; Saves the callee-saved registers on prev's stack and resumes next.
arch_switch:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [rdi], rsp
    mov rsp, [rsi]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; First code of a new thread: its stack was prepared with fn in rbx and the
; argument in r12.
arch_thread_entry:
    xor ebp, ebp
    mov rdi, rbx
    mov rsi, r12
    call thread_bootstrap
    ud2

section .rodata
align 8
isr_table:
%assign vector 0
%rep 256
    dq isr_ %+ vector
%assign vector vector + 1
%endrep

section .bss
align 8
saved_user_sp: resq 1
