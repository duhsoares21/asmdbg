; STK001 (corrigido) - game.asm
bits 64
default rel

global GameLoop
extern Orb_Tile_Collision

section .data
    orb_counter dd 0
    total_orbs dd 1

section .text

Process_Orb:
    sub rsp, 8
        call Orb_Tile_Collision
    add rsp, 8
    ret

GameLoop:
    mov dword [orb_counter], 0

    .orb_loop:
        mov edi, [orb_counter]

        sub rsp, 8
            call Process_Orb
        add rsp, 8

        inc dword [orb_counter]

        mov eax, [orb_counter]
        cmp eax, [total_orbs]
        jl .orb_loop

    ret
