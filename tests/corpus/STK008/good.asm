bits 64
default rel

global Spill
global Leaf
extern consume

section .text

Spill:
    sub rsp, 24
    mov qword [rsp + 8], 0              ; dentro da area reservada
    call consume
    add rsp, 24
    ret

Leaf:
    ; SysV: funcao folha pode usar a red zone de 128 bytes abaixo de RSP
    mov [rsp - 16], rdi
    mov rax, [rsp - 16]
    ret
