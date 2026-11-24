bits 64
default rel

global Sign

section .text

Sign:
    ; xmm0 = valor
    xorps xmm1, xmm1
    ucomiss xmm0, xmm1
    jbe .not_positive
    jae .positive                       ; EXPECT: FLAGS002
    .not_positive:
        xor eax, eax
        ret
    .positive:
        mov eax, 1
        ret
