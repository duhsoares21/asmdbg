; ABI002 (bug) - rdx usado depois de AddScore (que chama C e destroi rdx).
bits 64
default rel

global Destroy_Brick
extern IntToString

struc BrickMaterial
    .max_hits: resd 1
    .score_points: resd 1
endstruc

section .data
    material_table dq material_1
    material_1 dd 1, 100
    score dd 0
    hiscore dd 0

section .bss
    scoreBuffer resb 16

section .text

Destroy_Brick:
    ; edi = material (1..N)
    sub rsp, 8

    lea eax, [edi - 1]
    lea r9, [material_table]
    mov rdx, [r9 + rax * 8]

    mov edi, [rdx + BrickMaterial.score_points]
    call AddScore                       ; destroi rdx @clobber

    mov eax, [score]
    cmp eax, [hiscore]
    jb .done

    mov edi, edx                        ; EXPECT: ABI002 @use
    call UpdateHiScore

    .done:
        add rsp, 8
        ret

AddScore:
    add dword [score], edi

    sub rsp, 8
        mov edi, [score]
        lea rsi, [scoreBuffer]
        call IntToString
    add rsp, 8

    ret

UpdateHiScore:
    mov eax, [score]
    mov [hiscore], eax
    ret
