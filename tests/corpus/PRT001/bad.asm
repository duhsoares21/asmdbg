; PRT001 (bug) - length recebe o ponteiro do texto.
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
        mov rdx, rsi                    ; @def
        call TTF_SetTextString_sysv     ; EXPECT: PRT001 @call
    add rsp, 8

    ret
