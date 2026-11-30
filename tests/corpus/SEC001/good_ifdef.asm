bits 64
default rel

%ifdef WIN32
section .rdata
%else
section .rodata
%endif
    message db "ola", 0

global main

section .text

main:
    lea rax, [message]
    ret
