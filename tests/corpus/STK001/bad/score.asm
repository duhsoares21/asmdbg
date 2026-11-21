; STK001 - score.asm: ajustes locais "corretos", mas entrada desalinhada.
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
        call IntToString                ; EXPECT: STK001 @int
    add rsp, 8

    sub rsp, 8
        mov rdi, [ScoreValueOutput]
        lea rsi, [scoreBuffer]
        call UpdateText
    add rsp, 8

    ret
