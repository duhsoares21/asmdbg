bits 64
default rel

global Value

section .data
    used dd 7
    unused dd 9                         ; EXPECT: HYG006

section .text

Value:
    mov eax, [used]
    ret
