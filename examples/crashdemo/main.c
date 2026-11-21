/*
 * crashdemo - segundo projeto de exemplo do asmdbg (Win64 direto, sem wrappers SysV).
 * GameLoop (asm) chama Render (C) com RSP desalinhado em um dos caminhos (Step). Render
 * guarda um vetor SSE num buffer alinhado da pilha com movaps, como o codigo SSE do
 * harfbuzz: com RSP desalinhado a instrucao falha (mesma classe do crash antigo do
 * Brick Smash).
 */
#include <stdio.h>
#include <emmintrin.h>

volatile float sink;

__attribute__((noinline)) void Render(int frame)
{
    __attribute__((aligned(16))) float buf[4];
    __m128 v = _mm_set1_ps((float)frame);
    __asm__ volatile("movaps %1, %0" : "=m"(buf) : "x"(v));
    sink = buf[0];
    printf("frame %d\n", frame);
}

extern void GameLoop(int frames);

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    GameLoop(3);
    puts("fim");
    return 0;
}
