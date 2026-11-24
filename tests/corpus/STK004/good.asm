; STK004 (corrigido) - cada funcao com o seu proprio label local.
bits 64
default rel

global Ball_Wall_Collision
global Ball_Brick_Collision
global Ball_Paddle_Collision
global Bounce

section .data
    ball_x dd 0.0
    left_wall dd 0.0
    destroyed_bricks dd 0

section .text

Ball_Wall_Collision:
    movss xmm0, [ball_x]
    comiss xmm0, [left_wall]
    jae .done

    movss xmm0, [left_wall]
    movss [ball_x], xmm0

    .done:
        ret

Ball_Brick_Collision:
    mov eax, [destroyed_bricks]
    inc eax
    mov [destroyed_bricks], eax

    .done:
        ret

Ball_Paddle_Collision:
    test eax, eax
    jz Bounce                           ; inicio de funcao: tail call, nao STK004
    ret

Bounce:
    inc eax
    .skip:
        ret
