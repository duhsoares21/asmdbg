bits 64
default rel

extern count
global Render

section .text

Render:
    mov eax, [count]
    ret
