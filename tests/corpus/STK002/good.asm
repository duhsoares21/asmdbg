; STK002 (corrigido) - os dois lados ajustados.
bits 64
default rel

global Orb_Tile_Collision
extern MIX_PlayTrack_sysv

section .bss
    track_tile resq 1

section .text

Orb_Tile_Collision:
    mov rdi, [track_tile]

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
