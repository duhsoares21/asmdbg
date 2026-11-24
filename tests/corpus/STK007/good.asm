bits 64
default rel

global SetArg
global FrameArg

section .text

SetArg:
    push rbx
    sub rsp, 16
    mov qword [rsp + 8], 0              ; dentro da area reservada
    add rsp, 16
    pop rbx
    ret

FrameArg:
    push rbp
    mov rbp, rsp
    sub rsp, 16
    mov [rbp - 8], rdi                  ; variavel local abaixo de rbp
    leave
    ret
