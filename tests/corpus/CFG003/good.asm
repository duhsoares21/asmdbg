bits 64
default rel

global Pick
global Table

section .data
    handlers dq Handler                 ; endereco tomado: Handler e alcancavel

section .text

Pick:
    mov eax, edi
    test edi, edi
    jz .done
    add eax, 1
    .done:
        ret

Table:
    mov rax, [handlers]
    ret

Handler:
    xor eax, eax
    ret
