; STK005 (corrigido) - 32 bytes de shadow space + 8 de alinhamento.
bits 64
default rel

global PrintError
extern SDL_Log

section .rodata
    error_msg db "SDL error: %s", 10, 0

section .text

PrintError:
    ; rdi = mensagem
    sub rsp, 40

    mov rdx, rdi
    lea rcx, [error_msg]
    call SDL_Log

    add rsp, 40
    ret
