bits 64
default rel

global Triple

section .text

Triple:
    ; edi = valor
    mov eax, edi
    mov ecx, 3                          ; EXPECT: REG001
    lea eax, [rax + rax * 2]
    ret
