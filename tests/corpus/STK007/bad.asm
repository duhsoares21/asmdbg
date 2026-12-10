bits 64
default rel

global SetArg
global FrameArg

section .text

SetArg:
    push rbx
    mov qword [rsp + 8], 0              ; EXPECT: STK007
    pop rbx
    ret

FrameArg:
    push rbp
    mov rbp, rsp
    mov [rbp + 8], rdi                  ; EXPECT: STK007
    pop rbp
    ret
