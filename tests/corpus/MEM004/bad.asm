; MEM004 (bug) - acessos sem tamanho viram byte em simbolos dd (como num projeto real).
bits 64
default rel

global NextLevel
global CheckHits
global CheckExtraOrb

struc OrbDefinition
    .x: resd 1
    .is_extra: resb 1
    .padding: resb 3
endstruc

section .data
    current_level dd 1
    total_levels dd 4
    total_orbs dd 0
    sticky_flag db 0

section .bss
    tiles_hits resd 8
    orbs resb OrbDefinition_size * 4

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
        mov [total_orbs], 0            ; EXPECT: MEM004
        mov [sticky_flag], 1            ; simbolo db: byte e o tamanho certo
        ret

CheckHits:
    ; edi = indice do bloco
    lea r9, [tiles_hits]
    mov eax, edi
    cmp [r9 + rax * 4], 0               ; EXPECT: MEM004
    setle al
    movzx eax, al
    ret

CheckExtraOrb:
    ; edi = indice da orbe
    lea r8, [orbs]
    imul ecx, edi, OrbDefinition_size
    cmp [r8 + rcx + OrbDefinition.is_extra], 1 ; campo resb 1: ok
    sete al
    movzx eax, al
    ret
