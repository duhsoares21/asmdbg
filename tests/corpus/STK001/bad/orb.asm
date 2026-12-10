; STK001 (bug) - orb.asm: AddScore chamado sem 'sub rsp, 8'.
bits 64
default rel

global Orb_Tile_Collision
extern AddScore

%define TILE_HIT_POINTS 10

section .text

Orb_Tile_Collision:
    mov edi, TILE_HIT_POINTS
    call AddScore                       ; desalinhamento introduzido aqui @origin
    ret
