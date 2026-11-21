; STK001 (bug) - ball.asm: AddScore chamado sem 'sub rsp, 8'.
bits 64
default rel

global Ball_Brick_Collision
extern AddScore

%define BRICK_HIT_POINTS 10

section .text

Ball_Brick_Collision:
    mov edi, BRICK_HIT_POINTS
    call AddScore                       ; desalinhamento introduzido aqui @origin
    ret
