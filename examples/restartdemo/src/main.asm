; restartdemo - exemplo do TimeFlow: um defeito que so aparece depois de reiniciar.
;
; Programa DOS .COM (modo 13h) que joga sozinho duas rodadas de um "jogo" com uma bola.
; Na primeira rodada a bola anda; na segunda, depois de reiniciar, ela fica parada.
;
; O defeito: ball_counter so e zerado uma vez, no inicio do programa. O laco de cada frame
; (play_round) o deixa valendo total_balls, entao ao reiniciar setup_balls ja comeca no fim
; e nao da velocidade a nenhuma bola. A correcao seria zerar ball_counter no inicio de
; setup_balls.
;
; No asmdbg: Gravar (F6). No TimeFlow: Comparar A x B, alinhado por setup_round, com A = 1a
; rodada e B = 2a rodada. A divergencia aponta ball_counter (0 x 1) na entrada do laco de
; setup_balls, a ultima escrita em B e o trecho que so A executou.

org 100h

FRAMES  equ 12                  ; frames por rodada
ROUNDS  equ 2
BALL_Y  equ 100
COLOR   equ 14

start:
    mov ax, 13h
    int 10h
    mov ax, 0A000h
    mov es, ax
    mov word [ball_counter], 0  ; zerado so aqui, uma vez
    mov word [round], 0
next_round:
    call setup_round
    call play_round
    inc word [round]
    cmp word [round], ROUNDS
    jb next_round
    mov ax, 3
    int 10h
    mov ax, 4C00h
    int 21h

; Inicio de cada rodada: a bola volta ao lugar, parada; setup_balls lhe da velocidade.
setup_round:
    mov word [ball_x], 20
    mov word [ball_speed], 0
    call setup_balls
    ret

; Da velocidade a cada bola, de ball_counter ate total_balls.
setup_balls:
.count_ball:
    mov ax, [total_balls]
    cmp [ball_counter], ax
    jge .end
    mov bx, [ball_counter]
    shl bx, 1
    mov word [ball_speed + bx], 3
    inc word [ball_counter]
    jmp .count_ball
.end:
    ret

; Os frames da rodada: cada bola apaga, anda e desenha.
play_round:
    mov word [frame_count], 0
.frame:
    mov word [ball_counter], 0
.ball_loop:
    mov bx, [ball_counter]
    shl bx, 1
    mov al, 0
    call draw_ball
    mov ax, [ball_speed + bx]
    add [ball_x + bx], ax
    mov al, COLOR
    call draw_ball
    inc word [ball_counter]
    mov ax, [ball_counter]
    cmp ax, [total_balls]
    jb .ball_loop
    inc word [frame_count]
    cmp word [frame_count], FRAMES
    jb .frame
    ret

; Um quadrado 4x4 da cor al na posicao da bola bx/2.
draw_ball:
    mov di, [ball_x + bx]
    add di, 320 * BALL_Y
    mov cx, 4
.row:
    mov [es:di], al
    mov [es:di + 1], al
    mov [es:di + 2], al
    mov [es:di + 3], al
    add di, 320
    loop .row
    ret

total_balls  dw 1
ball_counter dw 0
round        dw 0
frame_count  dw 0
ball_x       dw 20
ball_speed   dw 0
