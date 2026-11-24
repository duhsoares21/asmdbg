; STK004 (bug) - 'Continue' pertence a Ball_Brick_Collision, mas outra funcao salta para ele.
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
    jae Continue                        ; EXPECT: STK004

    movss xmm0, [left_wall]
    movss [ball_x], xmm0
    jmp Continue                        ; EXPECT: STK004

Ball_Brick_Collision:
    mov eax, [destroyed_bricks]
    inc eax
    mov [destroyed_bricks], eax
Continue:
    ret

Ball_Paddle_Collision:
    test eax, eax
    jz Bounce.skip                      ; EXPECT: STK004
    ret

Bounce:
    inc eax
    .skip:
        ret
