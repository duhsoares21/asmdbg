; HYG001 (corrigido) - render.asm usa o simbolo exportado por score.asm.
bits 64
default rel

global RenderScore
extern ScoreValueOutput
extern TTF_DrawRendererText_sysv

section .data
    ScoreValueX dd 65.0
    ScoreValueY dd 10.0

section .text

RenderScore:
    sub rsp, 8
        mov rdi, [ScoreValueOutput]
        movss xmm0, [ScoreValueX]
        movss xmm1, [ScoreValueY]
        call TTF_DrawRendererText_sysv
    add rsp, 8

    ret
