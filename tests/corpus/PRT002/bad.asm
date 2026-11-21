; PRT002 (bug) - valor no lugar de endereco e endereco no lugar de valor.
bits 64
default rel

global CreateWindow
global InitText
global CreateScore
global UpdateScore
extern SDL_CreateWindowAndRenderer_sysv
extern TTF_CreateRendererTextEngine_sysv
extern TTF_CreateText_sysv
extern TTF_SetTextString_sysv

section .rodata
    title db "Brick Smash", 0

section .bss
    window resq 1
    renderer resq 1
    textEngine resq 1
    defaultFontFace resq 1
    ScoreValueOutput resq 1
    scoreBuffer resb 16

section .text

CreateWindow:
    sub rsp, 8
        lea rdi, [title]
        mov esi, 540
        mov edx, 800
        xor ecx, ecx
        lea r8, [window]
        lea r9, [renderer]
        call SDL_CreateWindowAndRenderer_sysv
    add rsp, 8

    ret

InitText:
    sub rsp, 8
        mov rdi, [renderer]
        call TTF_CreateRendererTextEngine_sysv  ; EXPECT: PRT002
    add rsp, 8

    mov [textEngine], rax
    ret

CreateScore:
    sub rsp, 8
        mov rdi, [textEngine]
        mov rsi, [defaultFontFace]
        lea rdx, [scoreBuffer]
        xor ecx, ecx
        call TTF_CreateText_sysv
    add rsp, 8

    mov [ScoreValueOutput], rax
    ret

UpdateScore:
    sub rsp, 8
        lea rdi, [ScoreValueOutput]
        lea rsi, [scoreBuffer]
        call UpdateText                 ; EXPECT: PRT002
    add rsp, 8

    ret

UpdateText:
    ; rdi = TTF_Text*, rsi = texto
    sub rsp, 8
        xor edx, edx
        call TTF_SetTextString_sysv
    add rsp, 8

    ret
