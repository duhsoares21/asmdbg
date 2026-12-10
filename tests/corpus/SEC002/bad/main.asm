bits 64
default rel

version dd 3                            ; EXPECT: SEC002
%include "bad/table.inc"

global main

section .text

main:
    mov eax, [version]
    add eax, [table + 4]
    ret
