; Access to user memory.  A page fault inside these routines that cannot be
; resolved continues at the fixup address from the exception table, so a bad
; pointer becomes an error return instead of a panic.
bits 32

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
section .extable progbits alloc noexec nowrite align=4
    dd %1, %2
section .text
%endmacro

section .text

; size_t arch_user_copy(void *dst, const void *src, size_t n) -> bytes left
arch_user_copy:
    push esi
    push edi
    mov edi, [esp + 12]
    mov esi, [esp + 16]
    mov edx, [esp + 20]
    USER_BEGIN
    mov ecx, edx
    shr ecx, 2
.words:
    rep movsd
    mov ecx, edx
    and ecx, 3
.bytes:
    rep movsb
.done:
    USER_END
    mov eax, ecx
    pop edi
    pop esi
    ret
.fix_words:
    ; A word straddles the end of the mapping: finish byte by byte, so that
    ; exactly the accessible bytes are copied.
    and edx, 3
    lea ecx, [ecx * 4 + edx]
    jmp .bytes
EXTABLE .words, .fix_words
EXTABLE .bytes, .done

; size_t arch_user_clear(void *dst, size_t n) -> bytes left
arch_user_clear:
    push edi
    mov edi, [esp + 8]
    mov ecx, [esp + 12]
    xor eax, eax
    USER_BEGIN
.store:
    rep stosb
.done:
    USER_END
    mov eax, ecx
    pop edi
    ret
EXTABLE .store, .done

; ssize_t arch_user_strncpy(char *dst, const char *src, size_t max)
; -> length without NUL, max when there is no NUL, -1 on a fault
arch_user_strncpy:
    push esi
    push edi
    mov edi, [esp + 12]
    mov esi, [esp + 16]
    mov edx, [esp + 20]
    xor ecx, ecx
    USER_BEGIN
.loop:
    cmp ecx, edx
    jae .done
.load:
    mov al, [esi + ecx]
    mov [edi + ecx], al
    test al, al
    jz .done
    inc ecx
    jmp .loop
.fault:
    mov ecx, -1
.done:
    USER_END
    mov eax, ecx
    pop edi
    pop esi
    ret
EXTABLE .load, .fault
