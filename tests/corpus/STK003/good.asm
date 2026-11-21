; STK003 (corrigido)
bits 64
default rel

global UpdateLives

section .data
    lives dd 3

section .text

UpdateLives:
    dec dword [lives]
    jnz .alive

    sub rsp, 8
        call GameOver
    add rsp, 8

    .alive:
        ret

GameOver:
    mov dword [lives], 3
    ret
