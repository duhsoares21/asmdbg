bits 64
default rel

section .rodata                         ; EXPECT: SEC001
    message db "ola", 0

global main

section .text

main:
    lea rax, [message]
    ret
