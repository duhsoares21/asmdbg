bits 64
default rel

section .data
version dd 3
%include "good/table.inc"

global main

section .text

main:
    mov eax, [version]
    add eax, [table + 4]
    lea rcx, [jump_table]
    add rax, [rcx]
    ret

jump_table:
    dq main
