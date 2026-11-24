bits 64
default rel
%include "bad/types.inc"
%include "bad/shapes.inc"

global LineLength

section .text

LineLength:
    ; rdi = Line*
    mov eax, [rdi + Line.b + Pt.x]
    sub eax, [rdi + Line.a + Pt.x]
    ret
