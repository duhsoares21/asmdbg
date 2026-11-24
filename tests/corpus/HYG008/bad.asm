bits 64
default rel

global Calc
extern Wrap_Used
extern Wrap_Twice

section .text

Calc:
    push rbx
    call Wrap_Used
    mov edi, eax
    call Wrap_Twice
    pop rbx
    ret
