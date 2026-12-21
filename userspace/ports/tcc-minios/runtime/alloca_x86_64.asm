; void *alloca(size_t size): the block starts at a multiple of 16.
bits 64
section .text.alloca progbits alloc exec nowrite align=16
global alloca
alloca:
    pop rdx                     ; return address
    sub rsp, rdi
    and rsp, -16
    mov rax, rsp
    jmp rdx

section .note.GNU-stack noalloc noexec nowrite progbits
