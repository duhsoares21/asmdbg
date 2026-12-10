bits 64
default rel

struc Orb
    .x: resd 1
    .y: resd 1
endstruc

global orbs
global MoveOrb
global ClearUpTo

section .bss
    orbs resb Orb_size * 8

section .text

MoveOrb:
    ; edi = indice da orbe
    lea r8, [orbs]
    mov eax, edi
    imul eax, Orb_size
    mov dword [r8 + rax + Orb.x], 0
    mov ecx, edi
    shl ecx, 3                          ; escala por shl (8 = Orb_size)
    mov dword [r8 + rcx + Orb.y], 0
    ret

ClearUpTo:
    ; edi = quantidade; percorre os elementos com rax como offset
    lea r8, [orbs]
    imul ecx, edi, Orb_size
    xor eax, eax
    .again:                             ; alvo de salto: o imul de ecx nao domina o acesso
        mov dword [r8 + rax + Orb.x], 1
        add eax, Orb_size
        cmp eax, ecx
        jb .again
    ret
