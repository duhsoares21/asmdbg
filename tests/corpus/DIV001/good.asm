bits 64
default rel

global Average
global SetCount
global PerSecond

section .data
    total dd 0
    count dd 1
    ticks_per_second dd 1000            ; nunca escrito: constante

section .text

SetCount:
    mov [count], edi
    ret

Average:
    mov eax, [total]
    xor edx, edx
    mov ecx, [count]
    test ecx, ecx
    jz .zero
    div ecx
    ret
    .zero:
        xor eax, eax
        ret

PerSecond:
    mov eax, edi
    xor edx, edx
    mov ecx, [ticks_per_second]
    div ecx
    ret
