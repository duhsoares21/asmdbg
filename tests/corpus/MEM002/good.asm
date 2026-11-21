; MEM002 (corrigido) - estado atual de src/ball.asm.
bits 64
default rel

global CheckHiScore

section .data
    score dd 0
    hiscore dd 0
    lives dd 3

section .text

CheckHiScore:
    mov eax, [score]
    cmp eax, [hiscore]
    jae .update
    ret

    .update:
        mov eax, [score]
        mov [hiscore], eax
        ret
