bits 64
default rel

global Value
global Message

section .data
    used dd 7
    table dq used                       ; usado so pelo endereco numa tabela
    msg db "oi", 0
    msg_len equ $ - msg                 ; usado so por equ

section .text

Value:
    mov rax, [table]
    mov eax, [rax]
    ret

Message:
    mov eax, msg_len
    ret
