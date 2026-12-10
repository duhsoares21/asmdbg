bits 64
default rel
global values
section .bss
values: resd 8
section .text
global inspect
inspect:
    lea r9, [values]
    mov eax, 0
    imul eax, 4
    cmp qword [r9 + rax], 0            ; EXPECT: MEM006
    ret
