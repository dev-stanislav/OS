; Program entry.  The kernel leaves argc, argv[], NULL, envp[], NULL, auxv[]
; on the stack.
bits 64
default rel
section .text._start progbits alloc exec nowrite align=16
global _start
extern __libc_start
_start:
    xor ebp, ebp
    mov rdi, rsp
    and rsp, -16
    call __libc_start
    hlt

section .note.GNU-stack noalloc noexec nowrite progbits
