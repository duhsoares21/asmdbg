bits 64
default rel

global Store

section .text

Store:
    sub rsp, 32                         ; entra com 8 mod 16 e continua 8 mod 16
    movaps [rsp], xmm0                  ; EXPECT: MEM008
    vmovaps [rsp], xmm1                 ; EXPECT: MEM008
    vmovdqa [rsp + 16], xmm2            ; EXPECT: MEM008
    pxor xmm0, [rsp]                    ; EXPECT: MEM008
    add rsp, 32
    ret
