; O placar do restartlive64: conta os frames. Tem um ball_counter proprio (nao global), com
; o mesmo nome do de main.asm: sao duas variaveis, e o TimeFlow as mostra como
; ball_counter@main e ball_counter@hud.

default rel

global hud_update

HUD_BALLS equ 3

section .bss
ball_counter    resd 1
hud_frames      resd 1
hud_balls       resd 1

section .text

; Conta as bolas desenhadas no placar (sempre HUD_BALLS) e o frame.
hud_update:
    mov dword [ball_counter], 0
.count:
    inc dword [ball_counter]
    mov eax, [ball_counter]
    cmp eax, HUD_BALLS
    jb .count
    mov [hud_balls], eax
    inc dword [hud_frames]
    ret
