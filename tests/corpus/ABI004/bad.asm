bits 64
default rel

global Scale

section .text

Scale:
    ; xmm0 = valor
    movaps xmm6, xmm0                   ; EXPECT: ABI004
    mulss xmm6, xmm6
    movaps xmm0, xmm6
    ret
