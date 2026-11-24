bits 64
default rel
%include "good/table.inc"

global First

section .text

First:
    mov eax, [shared_table + 0 * 4]
    ret
