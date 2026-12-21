; Kernel entry points for i686: eax = number, ebx ecx edx esi edi ebp = arguments.
bits 32
section .text.__syscall progbits alloc exec nowrite align=16
global __syscall
__syscall:                      ; (number, a, b, c, d, e, f)
    push ebx
    push esi
    push edi
    push ebp
    mov eax, [esp + 20]
    mov ebx, [esp + 24]
    mov ecx, [esp + 28]
    mov edx, [esp + 32]
    mov esi, [esp + 36]
    mov edi, [esp + 40]
    mov ebp, [esp + 44]
    int 0x80
    pop ebp
    pop edi
    pop esi
    pop ebx
    ret

section .text.__sigreturn_trampoline progbits alloc exec nowrite align=16
global __sigreturn_trampoline
; A signal handler returns here (sa_restorer); esp points just above the
; return address the kernel pushed.
__sigreturn_trampoline:
    mov eax, 18                 ; SYS_sigreturn
    int 0x80
    hlt

section .text.__thread_entry progbits alloc exec nowrite align=16
global __thread_entry
extern __thread_main
__thread_entry:                 ; entry(arg), alignment of the stack unknown
    mov eax, [esp + 4]
    xor ebp, ebp
    and esp, -16
    sub esp, 12
    push eax
    call __thread_main
    hlt

section .note.GNU-stack noalloc noexec nowrite progbits
