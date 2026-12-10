; ABI001 (bug) - Tile usa r12 sem salvar (como em src/tile.asm).
bits 64
default rel

global Tile

struc TileMaterial
    .max_hits: resd 1
    .score_points: resd 1
endstruc

section .data
    material_table dq material_1, material_2
    material_1 dd 1, 100
    material_2 dd 2, 200

section .bss
    tiles_hits resd 8

section .text

Tile:
    ; edi = indice do bloco, esi = material (1..N)
    mov eax, edi
    lea r10d, [esi - 1]                 ; indice da tabela

    lea r12, [material_table]           ; EXPECT: ABI001
    mov r12, [r12 + r10 * 8]

    lea r9, [tiles_hits]
    mov edx, [r12 + TileMaterial.max_hits]
    mov [r9 + rax * 4], edx

    ret
