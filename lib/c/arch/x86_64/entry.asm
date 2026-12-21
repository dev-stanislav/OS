; Kernel entry points for x86_64: rax = number, rdi rsi rdx r10 r8 r9 = arguments.
bits 64
default rel
section .text.__syscall progbits alloc exec nowrite align=16
global __syscall
__syscall:                      ; (number, a, b, c, d, e, f)
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, [rsp + 8]
    int 0x80
    ret

section .text.__sigreturn_trampoline progbits alloc exec nowrite align=16
global __sigreturn_trampoline
; A signal handler returns here (sa_restorer); rsp points just above the
; return address the kernel pushed.
__sigreturn_trampoline:
    mov eax, 18                 ; SYS_sigreturn
    int 0x80
    hlt

section .text.__thread_entry progbits alloc exec nowrite align=16
global __thread_entry
extern __thread_main
__thread_entry:                 ; entry(arg), alignment of the stack unknown
    xor ebp, ebp
    and rsp, -16
    call __thread_main
    hlt

section .note.GNU-stack noalloc noexec nowrite progbits
