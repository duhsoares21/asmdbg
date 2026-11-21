; STK005 (bug) - alinhado, mas sem shadow space para o callee Win64.
bits 64
default rel

global PrintError
extern SDL_Log

section .rodata
    error_msg db "SDL error: %s", 10, 0

section .text

PrintError:
    ; rdi = mensagem
    sub rsp, 8

    mov rdx, rdi
    lea rcx, [error_msg]
    call SDL_Log                        ; EXPECT: STK005

    add rsp, 8
    ret
