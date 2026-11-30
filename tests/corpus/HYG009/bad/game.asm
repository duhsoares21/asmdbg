bits 64
default rel

global count
global LoadLevel

section .bss
    count resd 1

section .text

LoadLevel:
    mov dword [count], 30
    ret
