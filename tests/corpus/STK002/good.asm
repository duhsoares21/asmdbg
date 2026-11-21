; STK002 (corrigido) - os dois lados ajustados.
bits 64
default rel

global Ball_Brick_Collision
extern MIX_PlayTrack_sysv

section .bss
    track_brick resq 1

section .text

Ball_Brick_Collision:
    mov rdi, [track_brick]

    sub rsp, 8
        call PlayAudio
    add rsp, 8

    ret

;=========================
; RDI = Track
;=========================
PlayAudio:
    push rbp
    mov rbp, rsp

    xor esi, esi
    call MIX_PlayTrack_sysv

    pop rbp
    ret
