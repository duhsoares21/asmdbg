; MEM002 (bug) - leitura de 8 bytes em simbolos 'dd'.
bits 64
default rel

global CheckHiScore

section .data
    score dd 0
    hiscore dd 0
    lives dd 3

section .text

CheckHiScore:
    mov rax, [score]                    ; EXPECT: MEM002
    cmp rax, [hiscore]                  ; EXPECT: MEM002
    jae .update
    ret

    .update:
        mov eax, [score]
        mov [hiscore], eax
        ret
