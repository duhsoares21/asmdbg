; HYG001 (bug) - render.asm importa um simbolo que ninguem exporta.
bits 64
default rel

global RenderScore
extern ScoreValueTexture                ; EXPECT: HYG001
extern TTF_DrawRendererText_sysv

section .data
    ScoreValueX dd 65.0
    ScoreValueY dd 10.0

section .text

RenderScore:
    sub rsp, 8
        mov rdi, [ScoreValueTexture]
        movss xmm0, [ScoreValueX]
        movss xmm1, [ScoreValueY]
        call TTF_DrawRendererText_sysv
    add rsp, 8

    ret
