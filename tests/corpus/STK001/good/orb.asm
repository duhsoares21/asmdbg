; STK001 (corrigido) - orb.asm
bits 64
default rel

global Orb_Tile_Collision
extern AddScore

%define TILE_HIT_POINTS 10

section .text

Orb_Tile_Collision:
    mov edi, TILE_HIT_POINTS

    sub rsp, 8
        call AddScore
    add rsp, 8

    ret
