; STK001 (corrigido) - hud.asm (igual ao bug)
bits 64
default rel

global UpdateText
extern TTF_SetTextString_sysv

section .text

UpdateText:
    ; rdi = TTF_Text*, rsi = texto
    sub rsp, 8
        xor edx, edx
        call TTF_SetTextString_sysv
    add rsp, 8

    ret
