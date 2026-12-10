; STK001 (bug) - game.asm: GameLoop chama Process_Orb sem ajustar RSP.
bits 64
default rel

global GameLoop
extern Orb_Tile_Collision

section .data
    orb_counter dd 0
    total_orbs dd 1

section .text

Process_Orb:
    call Orb_Tile_Collision           ; EXPECT: STK002 @accident
    ret

GameLoop:
    mov dword [orb_counter], 0

    .orb_loop:
        mov edi, [orb_counter]
        call Process_Orb               ; RSP = 8 mod 16 aqui @compensates

        inc dword [orb_counter]

        mov eax, [orb_counter]
        cmp eax, [total_orbs]
        jl .orb_loop

    ret
