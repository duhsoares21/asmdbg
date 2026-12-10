bits 64
default rel

section .rodata rdata
    message db "ola", 0

global main

section .text

main:
    lea rax, [message]
    ret
