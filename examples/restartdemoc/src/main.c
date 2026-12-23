/*
 * restartdemoc - exemplo do TimeFlow em C: um defeito que so aparece depois de reiniciar.
 *
 * Programa de console que joga sozinho duas rodadas de um "jogo" com uma bola. Na primeira
 * rodada a bola anda; na segunda, depois de reiniciar, ela fica parada. Cada rodada imprime
 * o valor de ball_counter na entrada de setup_balls e onde a bola terminou.
 *
 * O defeito: ball_counter so e zerado uma vez, no inicio do programa. O laco de cada frame
 * (play_round) o deixa valendo total_balls, entao ao reiniciar setup_balls ja comeca no fim
 * e nao da velocidade a nenhuma bola. A correcao seria zerar ball_counter no inicio de
 * setup_balls. hud.asm tem outro ball_counter, so dele (mesmo nome, outra variavel).
 *
 * No asmdbg: Gravar (F6). No TimeFlow: Comparar A x B, alinhado por setup_round, com A = 1a
 * rodada e B = 2a rodada. A divergencia aponta ball_counter (0 x 1) no laco de setup_balls,
 * a ultima escrita em B e o trecho que so A executou.
 */
#include <stdio.h>

#define FRAMES 12                       /* frames por rodada */
#define ROUNDS 2
#define SPEED 3

void hud_update(void);                  /* hud.asm */

static int total_balls = 1;
static int start_x = 20;
static int ball_counter;
static int round_number;
static int frame_count;
static int seen_counter;                /* o que setup_balls vai ler (para o relatorio) */
static int ball_x[4];
static int ball_speed[4];

/* Da velocidade a cada bola, de ball_counter ate total_balls. */
static void setup_balls(void) {
    while (ball_counter < total_balls) {
        ball_speed[ball_counter] = SPEED;
        ball_counter++;
    }
}

/* Inicio de cada rodada: a bola volta ao lugar, parada; setup_balls lhe da velocidade. */
static void setup_round(void) {
    ball_x[0] = start_x;
    ball_speed[0] = 0;
    seen_counter = ball_counter;
    setup_balls();
}

/* Os frames da rodada: cada bola anda pela sua velocidade; o placar conta o frame. */
static void play_round(void) {
    for (frame_count = 0; frame_count < FRAMES; frame_count++) {
        for (ball_counter = 0; ball_counter < total_balls; ball_counter++) {
            ball_x[ball_counter] += ball_speed[ball_counter];
        }
        hud_update();
    }
}

static void report(void) {
    printf("rodada %d: ball_counter = %d na entrada de setup_balls; a bola terminou em x = %d\n",
           round_number + 1, seen_counter, ball_x[0]);
}

int main(void) {
    ball_counter = 0;                   /* zerado so aqui, uma vez */
    for (round_number = 0; round_number < ROUNDS; round_number++) {
        setup_round();
        play_round();
        report();
    }
    return 0;
}
