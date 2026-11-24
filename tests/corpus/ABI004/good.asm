bits 64
default rel

global Scale
global SaveHome

section .text

Scale:
    sub rsp, 24
    movdqu [rsp], xmm6                  ; salva xmm6 na pilha
    movaps xmm6, xmm0
    mulss xmm6, xmm6
    movaps xmm0, xmm6
    movdqu xmm6, [rsp]                  ; restaura
    add rsp, 24
    ret

SaveHome:
    ; Win64: rbx salvo no home area do chamador e restaurado
    mov [rsp + 8], rbx
    mov ebx, ecx
    lea eax, [rbx + 1]
    mov rbx, [rsp + 8]
    ret
