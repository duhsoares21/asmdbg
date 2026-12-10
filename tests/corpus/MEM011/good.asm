bits 64
default rel

struc Tile
    .material: resd 1
    .hits: resd 1
endstruc

global tiles
global ColorOf

section .data
    palette dd 0xff0000, 0x00ff00, 0x0000ff

section .bss
    tiles resb Tile_size * 8

section .text

ColorOf:
    ; edi = indice do bloco
    lea r8, [tiles]
    imul eax, edi, Tile_size
    mov ecx, [r8 + rax + Tile.material]
    dec ecx
    cmp ecx, 3
    jae .none
    lea r9, [palette]
    mov eax, [r9 + rcx * 4]
    ret
    .none:
        xor eax, eax
        ret
