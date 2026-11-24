bits 64
default rel

struc Brick
    .material: resd 1
    .hits: resd 1
endstruc

global bricks
global ColorOf

section .data
    palette dd 0xff0000, 0x00ff00, 0x0000ff

section .bss
    bricks resb Brick_size * 8

section .text

ColorOf:
    ; edi = indice do tijolo
    lea r8, [bricks]
    imul eax, edi, Brick_size
    mov ecx, [r8 + rax + Brick.material]
    dec ecx
    lea r9, [palette]
    mov eax, [r9 + rcx * 4]             ; EXPECT: MEM011
    ret
