; STK001 (corrigido) - ball.asm
bits 64
default rel

global Ball_Brick_Collision
extern AddScore

%define BRICK_HIT_POINTS 10

section .text

Ball_Brick_Collision:
    mov edi, BRICK_HIT_POINTS

    sub rsp, 8
        call AddScore
    add rsp, 8

    ret
