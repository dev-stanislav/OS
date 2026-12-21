; A user program for the KTEST in arch/x86/user_test.c.  It is copied into a
; user page, so it must be position independent.  Called as entry(slot):
;   slot+0  result of ping          slot+12 1 = SSE state survived, 2 = lost
;   slot+4  result of a bad number  slot+16 registers at entry, OR-ed
;   slot+8  word at the TLS base    slot+24 stop flag    slot+28 progress
bits 64

global user_test_code
global user_test_code_end

section .rodata
user_test_code:
    mov rbx, rdi
    mov rax, rcx                    ; nothing of the kernel may leak in
    or rax, rdx
    or rax, rsi
    or rax, rbp
    or rax, r8
    or rax, r9
    or rax, r10
    or rax, r11
    or rax, r12
    or rax, r13
    or rax, r14
    or rax, r15
    mov [rbx + 16], rax
    xor eax, eax                    ; SYS_ping
    int 0x80
    mov [rbx], eax
    mov eax, 159                    ; no such system call
    int 0x80
    mov [rbx + 4], eax
    mov eax, [fs:0]
    mov [rbx + 8], eax
    movq xmm0, rbx                  ; a value no other thread has
.spin:
    movq rax, xmm0
    cmp rax, rbx
    jne .lost
    inc dword [rbx + 28]
    cmp dword [rbx + 24], 0
    je .spin
    mov dword [rbx + 12], 1
    jmp .exit
.lost:
    mov dword [rbx + 12], 2
.exit:
    mov eax, 144                    ; SYS_sysinfo(15, NULL, 0, 0): the test's
    mov edi, 15                     ; provider ends the thread
    xor esi, esi
    xor edx, edx
    xor r10d, r10d
    int 0x80
.hang:
    jmp .hang
user_test_code_end:
