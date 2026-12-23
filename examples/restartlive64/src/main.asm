; restartlive64 - exemplo do TimeFlow x86-64 para gravar ao vivo: o mesmo defeito do restartdemo64
; (ball_counter so e zerado uma vez), mas em varias rodadas e devagar, para dar tempo de pausar,
; continuar e fechar enquanto grava.
;
; Uso: restartlive64 [RODADAS [MS_POR_FRAME]] (padrao: 3 rodadas, 30 ms por frame; 12 frames por
; rodada). Cada rodada imprime o valor de ball_counter na entrada de setup_balls e onde a bola
; terminou: so a primeira anda. Marcador de frame do TimeFlow: o rotulo .frame de play_round.
;
; No TimeFlow: Comparar A x B alinhado por setup_round; cada entrada nela e uma rodada.

default rel

extern printf
extern atoi
extern Sleep
extern hud_update
global main

FRAMES  equ 12                  ; frames por rodada
SPEED   equ 3

section .data
total_balls     dd 1
start_x         dd 20
rounds          dd 3
delay_ms        dd 30
report_text     db "rodada %d: ball_counter = %d na entrada de setup_balls; a bola terminou em x = %d", 10, 0

section .bss
ball_counter    resd 1
round           resd 1
frame_count     resd 1
seen_counter    resd 1          ; o que setup_balls vai ler (para o relatorio)
ball_x          resd 4
ball_speed      resd 4
args            resq 1

section .text

main:
    push rbx
    sub rsp, 32
    mov ebx, ecx                ; argc
    mov [args], rdx             ; argv
    cmp ebx, 2
    jl .defaults
    mov rax, [args]
    mov rcx, [rax + 8]
    call atoi
    mov [rounds], eax
    cmp ebx, 3
    jl .defaults
    mov rax, [args]
    mov rcx, [rax + 16]
    call atoi
    mov [delay_ms], eax
.defaults:
    mov dword [ball_counter], 0 ; zerado so aqui, uma vez
    mov dword [round], 0
.next_round:
    call setup_round
    call play_round
    call report
    inc dword [round]
    mov eax, [round]
    cmp eax, [rounds]
    jb .next_round
    xor eax, eax
    add rsp, 32
    pop rbx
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
    mov ecx, [delay_ms]
    call Sleep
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
