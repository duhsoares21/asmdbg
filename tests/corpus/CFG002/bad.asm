bits 64
default rel

global Clamp
global Reset

section .data
    value dd 0

section .text

Clamp:
    cmp dword [value], 100
    jle .ok
    mov dword [value], 100
    .ok:
        mov eax, [value]                ; EXPECT: CFG002

Reset:
    mov dword [value], 0
    ret
