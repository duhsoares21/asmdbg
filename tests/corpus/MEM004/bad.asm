; MEM004 (bug) - acessos sem tamanho viram byte em simbolos dd (como no Brick Smash).
bits 64
default rel

global NextLevel
global CheckHits
global CheckExtraBall

struc BallDefinition
    .x: resd 1
    .is_extra: resb 1
    .padding: resb 3
endstruc

section .data
    current_level dd 1
    total_levels dd 4
    total_balls dd 0
    sticky_flag db 0

section .bss
    bricks_hits resd 8
    balls resb BallDefinition_size * 4

section .text

NextLevel:
    mov eax, [total_levels]
    cmp [current_level], eax            ; tamanho vem de eax: ok
    je .first

    inc [current_level]                 ; EXPECT: MEM004
    jmp .done

    .first:
        mov [current_level], 1          ; EXPECT: MEM004

    .done:
        mov [total_balls], 0            ; EXPECT: MEM004
        mov [sticky_flag], 1            ; simbolo db: byte e o tamanho certo
        ret

CheckHits:
    ; edi = indice do tijolo
    lea r9, [bricks_hits]
    mov eax, edi
    cmp [r9 + rax * 4], 0               ; EXPECT: MEM004
    setle al
    movzx eax, al
    ret

CheckExtraBall:
    ; edi = indice da bola
    lea r8, [balls]
    imul ecx, edi, BallDefinition_size
    cmp [r8 + rcx + BallDefinition.is_extra], 1 ; campo resb 1: ok
    sete al
    movzx eax, al
    ret
