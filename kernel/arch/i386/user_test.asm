; A user program for the KTEST in arch/x86/user_test.c.  It is copied into a
; user page, so it must be position independent.  Called as entry(slot):
;   slot+0  result of ping          slot+12 1 = SSE state survived, 2 = lost
;   slot+4  result of a bad number  slot+16 registers at entry, OR-ed
;   slot+8  word at the TLS base    slot+24 stop flag    slot+28 progress
bits 32

global user_test_code
global user_test_code_end

section .rodata
user_test_code:
    mov edi, [esp + 4]
    mov eax, ebx                    ; nothing of the kernel may leak in
    or eax, ecx
    or eax, edx
    or eax, esi
    or eax, ebp
    mov [edi + 16], eax
    xor eax, eax                    ; SYS_ping
    int 0x80
    mov [edi], eax
    mov eax, 159                    ; no such system call
    int 0x80
    mov [edi + 4], eax
    mov eax, [gs:0]
    mov [edi + 8], eax
    movd xmm0, edi                  ; a value no other thread has
.spin:
    movd eax, xmm0
    cmp eax, edi
    jne .lost
    inc dword [edi + 28]
    cmp dword [edi + 24], 0
    je .spin
    mov dword [edi + 12], 1
    jmp .exit
.lost:
    mov dword [edi + 12], 2
.exit:
    mov eax, 144                    ; SYS_sysinfo(15, NULL, 0, 0): the test's
    mov ebx, 15                     ; provider ends the thread
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    int 0x80
.hang:
    jmp .hang
user_test_code_end:
