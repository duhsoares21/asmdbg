; MEM001 (bug) - 8 bytes gravados num simbolo de 4.
bits 64
default rel

global CreateText

section .bss
    textInput resq 1
    textColor resb 4                    ; 4 bytes; textOutput vem logo depois
    textOutput resq 1

section .text

CreateText:
    ; rdi = texto, rsi = TTF_Text**, rdx = SDL_Color*
    mov [textInput], rdi
    mov [textOutput], rsi
    mov [textColor], rdx                ; EXPECT: MEM001
    ret
