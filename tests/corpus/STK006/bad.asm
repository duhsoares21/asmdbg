; STK006 (aviso) - RSP alterado por registrador e salto por tabela: o modelo nao conclui.
bits 64
default rel

global Grow
global Dispatch
extern consume

section .data
    table dq Grow, Grow

section .text

Grow:
    ; rdi = bytes a reservar na pilha
    push rbp
    mov rbp, rsp
    sub rsp, rdi                        ; RSP agora depende de rdi @dyn
    mov rdi, rsp
    call consume                        ; EXPECT: STK006 @call
    leave
    ret

Dispatch:
    ; rdi = indice
    lea rax, [table]
    jmp [rax + rdi * 8]                 ; EXPECT: STK006
