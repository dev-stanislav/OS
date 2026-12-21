; void *alloca(size_t size): the block starts at a multiple of 16.
bits 32
section .text.alloca progbits alloc exec nowrite align=16
global alloca
alloca:
    pop edx                     ; return address
    pop eax
    sub esp, eax
    and esp, -16
    mov eax, esp
    push eax                    ; the caller removes its argument
    push edx
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
