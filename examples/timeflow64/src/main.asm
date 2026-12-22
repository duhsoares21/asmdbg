; Exemplo do TimeFlow x86-64: um laco de "frames" que escreve em variaveis globais de
; varios jeitos (inc, add, indireto por registrador, byte, word, float, 16 bytes, rep stosb,
; stosq, pilha) e uma segunda thread que tambem roda codigo do projeto.
bits 64
default rel

global main
extern CreateThread
extern WaitForSingleObject
extern CloseHandle

section .data
counter     dd 0
total       dq 0
arr         times 16 dd 0
flags       db 0, 0, 0, 0
words       dw 0, 0
fvals       dd 1.0, 2.0, 3.0, 4.0
limit       dd 3000000
worker_count dd 0

section .bss
buf         resb 64
last_index  resd 1
thread      resq 1

section .text
step:                               ; escreve pelo ponteiro recebido em rcx
    mov eax, [counter]
    and eax, 15
    mov [rcx + rax*4], eax
    ret

worker:                             ; a outra thread
    mov ecx, 2000000
.again:
    inc dword [worker_count]
    dec ecx
    jnz .again
    xor eax, eax
    ret

main:
    push rbx
    push rdi
    sub rsp, 56
    xor ecx, ecx
    xor edx, edx
    lea r8, [worker]
    xor r9d, r9d
    mov qword [rsp + 32], 0
    mov qword [rsp + 40], 0
    call CreateThread
    mov [thread], rax
    xor ebx, ebx
.frame:
    inc dword [counter]
    mov eax, [counter]
    add qword [total], rax
    mov edx, eax
    and edx, 15
    mov [last_index], edx
    lea rcx, [arr]
    call step
    mov byte [flags + 1], al
    mov word [words + 2], ax
    cvtsi2ss xmm0, ebx
    movss [fvals + 4], xmm0
    movups xmm1, [fvals]
    movups [buf], xmm1
    mov [rsp + 48], eax             ; pilha: fica fora do diario
    lea rdi, [buf + 16]
    mov ecx, 8
    mov al, bl
    rep stosb
    lea rdi, [buf + 32]
    mov rax, rbx
    stosq
    test ebx, 1
    jz .even
    inc byte [flags + 2]
.even:
    inc ebx
    cmp ebx, [limit]
    jb .frame
    mov rcx, [thread]
    mov edx, -1
    call WaitForSingleObject
    mov rcx, [thread]
    call CloseHandle
    add rsp, 56
    pop rdi
    pop rbx
    xor eax, eax
    ret
