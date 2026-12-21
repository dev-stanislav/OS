; Program entry.  The kernel leaves argc, argv[], NULL, envp[], NULL, auxv[]
; on the stack.
bits 32
section .text._start progbits alloc exec nowrite align=16
global _start
extern __libc_start
_start:
    xor ebp, ebp
    mov eax, esp
    and esp, -16
    sub esp, 12
    push eax
    call __libc_start
    hlt

section .note.GNU-stack noalloc noexec nowrite progbits
