; PRT003 (bug) - ptsize (float) passado em esi.
bits 64
default rel

global LoadFont
extern TTF_OpenFont_sysv

section .data
    arialFont db "..\fonts\synth.ttf", 0
    defaultFontSize dd 16.0

section .bss
    defaultFontFace resq 1

section .text

LoadFont:
    sub rsp, 8
        lea rdi, [arialFont]
        mov esi, [defaultFontSize]
        call TTF_OpenFont_sysv          ; EXPECT: PRT003
    add rsp, 8

    mov [defaultFontFace], rax
    ret
