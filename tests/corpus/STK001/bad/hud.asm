; STK001 - hud.asm: a chamada externa que quebra (crash no harfbuzz).
bits 64
default rel

global UpdateText
extern TTF_SetTextString_sysv

section .text

UpdateText:
    ; rdi = TTF_Text*, rsi = texto
    sub rsp, 8
        xor edx, edx
        call TTF_SetTextString_sysv     ; EXPECT: STK001 @crash
    add rsp, 8

    ret
