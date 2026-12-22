; restartdemo64 - exemplo do TimeFlow x86-64: um defeito que so aparece depois de reiniciar.
;
; Programa de console que joga sozinho duas rodadas de um "jogo" com uma bola. Na primeira
; rodada a bola anda; na segunda, depois de reiniciar, ela fica parada. Cada rodada imprime
; o valor de ball_counter na entrada de setup_balls e onde a bola terminou.
;
; O defeito: ball_counter so e zerado uma vez, no inicio do programa. O laco de cada frame
; (play_round) o deixa valendo total_balls, entao ao reiniciar setup_balls ja comeca no fim
; e nao da velocidade a nenhuma bola. A correcao seria zerar ball_counter no inicio de
; setup_balls. hud.asm tem outro ball_counter, so dele (mesmo nome, outra variavel).
;
; No asmdbg: Gravar (F6). No TimeFlow: Comparar A x B, alinhado por setup_round, com A = 1a
; rodada e B = 2a rodada. A divergencia aponta ball_counter (0 x 1) no laco de setup_balls,
; a ultima escrita em B e o trecho que so A executou.

default rel

extern printf
extern hud_update
global main

FRAMES  equ 12                  ; frames por rodada
ROUNDS  equ 2
SPEED   equ 3

section .data
total_balls     dd 1
start_x         dd 20
report_text     db "rodada %d: ball_counter = %d na entrada de setup_balls; a bola terminou em x = %d", 10, 0

section .bss
ball_counter    resd 1
round           resd 1
frame_count     resd 1
seen_counter    resd 1          ; o que setup_balls vai ler (para o relatorio)
ball_x          resd 4
ball_speed      resd 4

section .text

main:
    sub rsp, 40
    mov dword [ball_counter], 0 ; zerado so aqui, uma vez
    mov dword [round], 0
.next_round:
    call setup_round
    call play_round
    call report
    inc dword [round]
    cmp dword [round], ROUNDS
    jb .next_round
    xor eax, eax
    add rsp, 40
    ret

; Inicio de cada rodada: a bola volta ao lugar, parada; setup_balls lhe da velocidade.
setup_round:
    mov eax, [start_x]
    mov [ball_x], eax
    mov dword [ball_speed], 0
    mov eax, [ball_counter]
    mov [seen_counter], eax
    call setup_balls
    ret

; Da velocidade a cada bola, de ball_counter ate total_balls.
setup_balls:
.count_ball:
    mov eax, [total_balls]
    cmp [ball_counter], eax
    jge .end
    mov eax, [ball_counter]
    lea rdx, [ball_speed]
    mov dword [rdx + rax*4], SPEED
    inc dword [ball_counter]
    jmp .count_ball
.end:
    ret

; Os frames da rodada: cada bola anda pela sua velocidade; o placar conta o frame.
play_round:
    sub rsp, 40
    mov dword [frame_count], 0
.frame:
    mov dword [ball_counter], 0
.ball_loop:
    mov eax, [ball_counter]
    lea rdx, [ball_speed]
    mov ecx, [rdx + rax*4]
    lea rdx, [ball_x]
    add [rdx + rax*4], ecx
    inc dword [ball_counter]
    mov eax, [ball_counter]
    cmp eax, [total_balls]
    jb .ball_loop
    call hud_update
    inc dword [frame_count]
    cmp dword [frame_count], FRAMES
    jb .frame
    add rsp, 40
    ret

report:
    sub rsp, 40
    lea rcx, [report_text]
    mov edx, [round]
    inc edx
    mov r8d, [seen_counter]
    mov r9d, [ball_x]
    call printf
    add rsp, 40
    ret
