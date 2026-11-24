bits 64
default rel

struc Ball
    .x: resd 1
    .y: resd 1
endstruc

global balls
global MoveBall
global ClearUpTo

section .bss
    balls resb Ball_size * 8

section .text

MoveBall:
    ; edi = indice da bola
    lea r8, [balls]
    mov eax, edi
    imul eax, Ball_size
    mov dword [r8 + rax + Ball.x], 0
    mov ecx, edi
    shl ecx, 3                          ; escala por shl (8 = Ball_size)
    mov dword [r8 + rcx + Ball.y], 0
    ret

ClearUpTo:
    ; edi = quantidade; percorre os elementos com rax como offset
    lea r8, [balls]
    imul ecx, edi, Ball_size
    xor eax, eax
    .again:                             ; alvo de salto: o imul de ecx nao domina o acesso
        mov dword [r8 + rax + Ball.x], 1
        add eax, Ball_size
        cmp eax, ecx
        jb .again
    ret
