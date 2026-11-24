; STK006 (ok) - mesma reserva dinamica, realinhada; despacho com saltos diretos.
bits 64
default rel

global Grow
global Dispatch
global Thunk
extern consume

section .data
    handler dq Grow

section .text

Grow:
    ; rdi = bytes a reservar na pilha
    push rbp
    mov rbp, rsp
    sub rsp, rdi
    and rsp, -16                        ; alinhamento volta a ser conhecido
    mov rdi, rsp
    call consume
    leave                               ; profundidade restaurada por rbp
    ret

Dispatch:
    ; rdi = indice
    test rdi, rdi
    jz Grow
    jmp Grow

Thunk:
    mov rax, [handler]
    jmp rax                             ; tail call indireto, RSP alinhado: analisavel
