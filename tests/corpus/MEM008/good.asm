bits 64
default rel

global Store

section .text

Store:
    sub rsp, 40                         ; 0 mod 16
    movaps [rsp], xmm0
    vmovaps [rsp], xmm1
    vmovdqa [rsp + 16], xmm2
    pxor xmm0, [rsp]
    movups [rsp + 8], xmm0              ; movups nao exige alinhamento
    vmovups [rsp + 8], xmm1
    add rsp, 40
    ret
