; MEM003 (bug) - campo de 1 byte lido com 4 bytes no fim do simbolo.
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
        mov r8d, [textColor + SDL_Color.a]      ; EXPECT: MEM003
        call TTF_SetTextColor_sysv
    add rsp, 8

    ret
