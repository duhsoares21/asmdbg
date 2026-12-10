; STK002 (bug) - PlayAudio so funciona porque e chamado desalinhado.
bits 64
default rel

global Orb_Tile_Collision
extern MIX_PlayTrack_sysv

section .bss
    track_tile resq 1

section .text

Orb_Tile_Collision:
    mov rdi, [track_tile]
    call PlayAudio                      ; RSP = 8 mod 16 aqui @compensates
    ret

;=========================
; RDI = Track
;=========================
PlayAudio:
    push rbp
    mov rbp, rsp
    sub rsp, 8

    xor esi, esi
    call MIX_PlayTrack_sysv             ; EXPECT: STK002 @accident

    add rsp, 8
    pop rbp
    ret
