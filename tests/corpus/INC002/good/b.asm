bits 64
default rel
%include "good/table.inc"

global Second

section .text

Second:
    mov eax, [shared_table + 1 * 4]
    ret
