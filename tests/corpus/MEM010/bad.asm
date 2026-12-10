bits 64
default rel

struc Orb
    .x: resd 1
    .y: resd 1
endstruc

global orbs
global MoveOrb

section .bss
    orbs resb Orb_size * 8

section .text

MoveOrb:
    ; edi = indice da orbe
    lea r8, [orbs]
    mov ecx, edi
    imul ecx, Orb_size
    mov eax, edi
    mov dword [r8 + rax + Orb.x], 0    ; EXPECT: MEM010
    ret
