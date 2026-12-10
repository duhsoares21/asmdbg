; STK004 (bug) - 'Continue' pertence a Orb_Tile_Collision, mas outra funcao salta para ele.
bits 64
default rel

global Orb_Wall_Collision
global Orb_Tile_Collision
global Orb_Bar_Collision
global Bounce

section .data
    orb_x dd 0.0
    left_wall dd 0.0
    destroyed_tiles dd 0

section .text

Orb_Wall_Collision:
    movss xmm0, [orb_x]
    comiss xmm0, [left_wall]
    jae Continue                        ; EXPECT: STK004

    movss xmm0, [left_wall]
    movss [orb_x], xmm0
    jmp Continue                        ; EXPECT: STK004

Orb_Tile_Collision:
    mov eax, [destroyed_tiles]
    inc eax
    mov [destroyed_tiles], eax
Continue:
    ret

Orb_Bar_Collision:
    test eax, eax
    jz Bounce.skip                      ; EXPECT: STK004
    ret

Bounce:
    inc eax
    .skip:
        ret
