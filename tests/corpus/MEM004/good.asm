; MEM004 (corrigido) - tamanho explicito onde o alvo e dd.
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
    cmp [current_level], eax
    je .first

    inc dword [current_level]
    jmp .done

    .first:
        mov dword [current_level], 1

    .done:
        mov dword [total_balls], 0
        mov byte [sticky_flag], 1
        ret

CheckHits:
    ; edi = indice do tijolo
    lea r9, [bricks_hits]
    mov eax, edi
    cmp dword [r9 + rax * 4], 0
    setle al
    movzx eax, al
    ret

CheckExtraBall:
    ; edi = indice da bola
    lea r8, [balls]
    imul ecx, edi, BallDefinition_size
    cmp [r8 + rcx + BallDefinition.is_extra], 1
    sete al
    movzx eax, al
    ret
