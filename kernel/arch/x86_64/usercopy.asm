; Access to user memory.  A page fault inside these routines that cannot be
; resolved continues at the fixup address from the exception table, so a bad
; pointer becomes an error return instead of a panic.
bits 64
default rel

extern smap_enabled
global arch_user_copy
global arch_user_clear
global arch_user_strncpy

%macro USER_BEGIN 0
    cmp byte [smap_enabled], 0
    je %%skip
    stac
%%skip:
%endmacro
%macro USER_END 0
    cmp byte [smap_enabled], 0
    je %%skip
    clac
%%skip:
%endmacro
%macro EXTABLE 2
section .extable progbits alloc noexec nowrite align=8
    dq %1, %2
section .text
%endmacro

section .text

; size_t arch_user_copy(void *dst, const void *src, size_t n) -> bytes left
arch_user_copy:
    USER_BEGIN
    mov rcx, rdx
    shr rcx, 3
.quads:
    rep movsq
    mov rcx, rdx
    and ecx, 7
.bytes:
    rep movsb
.done:
    USER_END
    mov rax, rcx
    ret
.fix_quads:
    ; A word straddles the end of the mapping: finish byte by byte, so that
    ; exactly the accessible bytes are copied.
    and edx, 7
    lea rcx, [rcx * 8 + rdx]
    jmp .bytes
EXTABLE .quads, .fix_quads
EXTABLE .bytes, .done

; size_t arch_user_clear(void *dst, size_t n) -> bytes left
arch_user_clear:
    mov rcx, rsi
    xor eax, eax
    USER_BEGIN
.store:
    rep stosb
.done:
    USER_END
    mov rax, rcx
    ret
EXTABLE .store, .done

; ssize_t arch_user_strncpy(char *dst, const char *src, size_t max)
; -> length without NUL, max when there is no NUL, -1 on a fault
arch_user_strncpy:
    xor ecx, ecx
    USER_BEGIN
.loop:
    cmp rcx, rdx
    jae .done
.load:
    mov al, [rsi + rcx]
    mov [rdi + rcx], al
    test al, al
    jz .done
    inc rcx
    jmp .loop
.fault:
    mov rcx, -1
.done:
    USER_END
    mov rax, rcx
    ret
EXTABLE .load, .fault
