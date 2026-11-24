bits 64
default rel

global Triple
global Fill

section .text

Triple:
    ; edi = valor
    mov eax, edi
    lea eax, [rax + rax * 2]
    ret

Fill:
    ; rdi = destino, esi = byte, edx = quantidade (rep stosb le rax, rcx e rdi)
    mov eax, esi
    mov ecx, edx
    rep stosb
    ret
