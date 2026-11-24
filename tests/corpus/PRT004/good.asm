; PRT004 (corrigido)
bits 64
default rel

%include "SDL_structs.inc"

global LoadFont
global RenderText
global KeepFont
extern TTF_OpenFont_sysv
extern TTF_DrawRendererText_sysv

section .data
    arialFont db "..\fonts\synth.ttf", 0
    defaultFontSize dd 16.0
    font_failed dd 0
    text_failed dd 0

section .bss
    defaultFontFace resq 1

section .text

LoadFont:
    sub rsp, 8
        lea rdi, [arialFont]
        movss xmm0, [defaultFontSize]
        call TTF_OpenFont_sysv
        mov [defaultFontFace], rax
    add rsp, 8

    test rax, rax
    jz .error

    ret

    .error:
        mov dword [font_failed], 1
        ret

RenderText:
    ; rdi = SDL_FRect*, rsi = TTF_Text*
    movss xmm0, [rdi + SDL_FRect.x]
    movss xmm1, [rdi + SDL_FRect.y]

    mov rdi, rsi

    sub rsp, 8
        call TTF_DrawRendererText_sysv
    add rsp, 8

    test al, al
    jz .error

    ret

    .error:
        mov dword [text_failed], 1
        ret

KeepFont:
    sub rsp, 8
        lea rdi, [arialFont]
        movss xmm0, [defaultFontSize]
        call TTF_OpenFont_sysv
    add rsp, 8
    mov rcx, rax
    test rcx, rcx
    jz .error
    mov [defaultFontFace], rcx
    ret

    .error:
        ret
