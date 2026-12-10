bits 64
default rel

global Check

section .text

Check:
    ; edi = valor, esi = contador
    cmp edi, 5
    add esi, 1
    je .equal                           ; EXPECT: FLAGS001
    cmp edi, 10
    inc esi
    jl .less                            ; EXPECT: FLAGS001
    xor eax, eax
    ret

    .equal:
        mov eax, 1
        ret

    .less:
        mov eax, 2
        ret
