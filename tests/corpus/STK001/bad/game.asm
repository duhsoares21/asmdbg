; STK001 (bug) - game.asm: GameLoop chama Process_Ball sem ajustar RSP.
bits 64
default rel

global GameLoop
extern Ball_Brick_Collision

section .data
    ball_counter dd 0
    total_balls dd 1

section .text

Process_Ball:
    call Ball_Brick_Collision           ; EXPECT: STK002 @accident
    ret

GameLoop:
    mov dword [ball_counter], 0

    .ball_loop:
        mov edi, [ball_counter]
        call Process_Ball               ; RSP = 8 mod 16 aqui @compensates

        inc dword [ball_counter]

        mov eax, [ball_counter]
        cmp eax, [total_balls]
        jl .ball_loop

    ret
