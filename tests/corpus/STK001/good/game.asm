; STK001 (corrigido) - game.asm
bits 64
default rel

global GameLoop
extern Ball_Brick_Collision

section .data
    ball_counter dd 0
    total_balls dd 1

section .text

Process_Ball:
    sub rsp, 8
        call Ball_Brick_Collision
    add rsp, 8
    ret

GameLoop:
    mov dword [ball_counter], 0

    .ball_loop:
        mov edi, [ball_counter]

        sub rsp, 8
            call Process_Ball
        add rsp, 8

        inc dword [ball_counter]

        mov eax, [ball_counter]
        cmp eax, [total_balls]
        jl .ball_loop

    ret
