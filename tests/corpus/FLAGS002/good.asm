bits 64
default rel

global Sign
global Compare

section .text

Sign:
    ; xmm0 = valor
    xorps xmm1, xmm1
    ucomiss xmm0, xmm1
    jbe .not_positive
    mov eax, 1
    ret
    .not_positive:
        xor eax, eax
        ret

Compare:
    ; edi, esi: tres saidas com um cmp so (cada Jcc ainda tem os dois lados possiveis)
    cmp edi, esi
    jl .less
    jg .greater
    xor eax, eax
    ret
    .less:
        mov eax, -1
        ret
    .greater:
        mov eax, 1
        ret
