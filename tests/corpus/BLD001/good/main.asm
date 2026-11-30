bits 64
default rel
%include "good/table.inc"

global main

section .rdata
    scale dd 2

section .text

main:
    mov eax, [table]
    imul eax, [scale]
    ret
