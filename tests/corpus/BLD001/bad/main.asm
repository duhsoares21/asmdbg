bits 64                                 ; EXPECT: BLD001
default rel
%include "bad/table.inc"

global main

section .rodata                         ; EXPECT: SEC001
    scale dd 2

section .text

main:
    mov eax, [table]
    imul eax, [scale]
    ret
