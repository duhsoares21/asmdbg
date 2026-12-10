; STK001 (corrigido) - score.asm (igual ao bug; so a entrada muda)
bits 64
default rel

global AddScore
extern IntToString
extern UpdateText

section .bss
    ScoreValueOutput resq 1
    scoreBuffer resb 16

section .data
    score dd 0

section .text

AddScore:
    add dword [score], edi

    sub rsp, 8
        call UpdateScore
    add rsp, 8

    ret

UpdateScore:
    sub rsp, 8
        mov edi, [score]
        lea rsi, [scoreBuffer]
        call IntToString
    add rsp, 8

    sub rsp, 8
        mov rdi, [ScoreValueOutput]
        lea rsi, [scoreBuffer]
        call UpdateText
    add rsp, 8

    ret
