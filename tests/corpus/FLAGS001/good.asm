bits 64
default rel

global Loop
global Carry
global Wide
global FloatCmp

section .text

Loop:
    ; edi = n
    mov ecx, edi
    cmp edi, 0
    je .done
    .next:
        dec ecx                         ; flags novas e deliberadas: o cmp ja foi consumido
        jnz .next
    .done:
        ret

Carry:
    cmp edi, esi
    inc edx                             ; inc preserva CF
    jc .below
    ret
    .below:
        ret

Wide:
    ; soma de 128 bits: [rdi] += [rsi]
    mov rax, [rsi]
    add [rdi], rax
    mov rax, [rsi + 8]
    adc [rdi + 8], rax
    ret

FloatCmp:
    ucomiss xmm0, xmm1
    ja .greater
    xor eax, eax
    ret
    .greater:
        mov eax, 1
        ret
