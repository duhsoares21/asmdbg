; MEM003 (corrigido) - estado atual de src/HUD.asm.
bits 64
default rel

%include "SDL_structs.inc"

global ApplyColor
extern TTF_SetTextColor_sysv

section .bss
    textColor resb 4
    textOutput resq 1

section .text

ApplyColor:
    ; rdi = TTF_Text*
    sub rsp, 8
        movzx esi, byte [textColor + SDL_Color.r]
        movzx edx, byte [textColor + SDL_Color.g]
        movzx ecx, byte [textColor + SDL_Color.b]
        movzx r8d, byte [textColor + SDL_Color.a]
        call TTF_SetTextColor_sysv
    add rsp, 8

    ret
