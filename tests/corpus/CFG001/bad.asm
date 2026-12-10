bits 64
default rel

global Finish

section .data
    counter dd 0

section .text

Finish:
    mov eax, [counter]
    inc eax
    mov [counter], eax                  ; EXPECT: CFG001
