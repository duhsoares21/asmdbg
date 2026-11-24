bits 64
default rel

struc Ball
    .x: resd 1
    .y: resd 1
endstruc

global balls
global MoveBall

section .bss
    balls resb Ball_size * 8

section .text

MoveBall:
    ; edi = indice da bola
    lea r8, [balls]
    mov ecx, edi
    imul ecx, Ball_size
    mov eax, edi
    mov dword [r8 + rax + Ball.x], 0    ; EXPECT: MEM010
    ret
