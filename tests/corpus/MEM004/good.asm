; MEM004 (corrigido) - tamanho explicito onde o alvo e dd.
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
    cmp [current_level], eax
    je .first

    inc dword [current_level]
    jmp .done

    .first:
        mov dword [current_level], 1

    .done:
        mov dword [total_orbs], 0
        mov byte [sticky_flag], 1
        ret

CheckHits:
    ; edi = indice do bloco
    lea r9, [tiles_hits]
    mov eax, edi
    cmp dword [r9 + rax * 4], 0
    setle al
    movzx eax, al
    ret

CheckExtraOrb:
    ; edi = indice da orbe
    lea r8, [orbs]
    imul ecx, edi, OrbDefinition_size
    cmp [r8 + rcx + OrbDefinition.is_extra], 1
    sete al
    movzx eax, al
    ret
