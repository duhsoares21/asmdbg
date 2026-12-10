bits 64
default rel

global Average
global SetCount

section .data
    total dd 0
    count dd 1

section .text

SetCount:
    mov [count], edi
    ret

Average:
    mov eax, [total]
    xor edx, edx
    mov ecx, [count]
    div ecx                             ; EXPECT: DIV001
    ret
