; STK003 (bug) - saida antecipada sem desfazer o 'sub rsp, 8'.
bits 64
default rel

global UpdateLives

section .data
    lives dd 3

section .text

UpdateLives:
    sub rsp, 8

    dec dword [lives]
    jnz .alive                          ; chega em .alive com 8 bytes a mais

    call GameOver
    add rsp, 8

    .alive:
        ret                             ; EXPECT: STK003

GameOver:
    mov dword [lives], 3
    ret
