; PRT001 (corrigido) - length = 0 (texto terminado em zero).
bits 64
default rel

global UpdateScore
extern TTF_SetTextString_sysv

section .bss
    ScoreValueOutput resq 1
    scoreBuffer resb 16

section .text

UpdateScore:
    sub rsp, 8
        mov rdi, [ScoreValueOutput]
        lea rsi, [scoreBuffer]
        call UpdateText
    add rsp, 8

    ret

UpdateText:
    ; rdi = TTF_Text*, rsi = texto
    sub rsp, 8
        xor edx, edx
        call TTF_SetTextString_sysv
    add rsp, 8

    ret
