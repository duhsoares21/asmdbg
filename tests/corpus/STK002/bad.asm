; STK002 (bug) - PlayAudio so funciona porque e chamado desalinhado.
bits 64
default rel

global Ball_Brick_Collision
extern MIX_PlayTrack_sysv

section .bss
    track_brick resq 1

section .text

Ball_Brick_Collision:
    mov rdi, [track_brick]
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
