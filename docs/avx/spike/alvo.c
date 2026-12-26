/* CM8a: alvo.exe loop N | threads | espera | cair. Os valores seguem valor(), repetida em medir.py. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

void carregar(const void *entrada, void *saida);
void girar(const void *entrada);
void cair(const void *entrada);
volatile int pronto, libera;

static uint32_t valor(uint32_t semente, uint32_t i) {
    uint32_t x = semente * 2654435761u + i * 40503u + 1;
    x ^= x >> 15; x *= 2246822519u;
    x ^= x >> 13; x *= 3266489917u;
    return x ^ x >> 16;
}
static void encher(uint32_t semente, uint32_t t[128]) {
    for (uint32_t i = 0; i < 128; i++) t[i] = valor(semente, i);
}
static DWORD WINAPI outra(void *p) {
    (void)p;
    alignas(32) uint32_t t[128];
    encher(1000000, t);
    girar(t);
    return 0;
}
int main(int argc, char **argv) {
    alignas(32) uint32_t t[128], s[128];
    const char *modo = argc > 1 ? argv[1] : "loop";
    int n = argc > 2 ? atoi(argv[2]) : 1;
    HANDLE h = nullptr;
    if (!strcmp(modo, "threads") || !strcmp(modo, "espera")) {
        h = CreateThread(nullptr, 0, outra, nullptr, 0, nullptr);
        while (!pronto) Sleep(1);
    }
    if (!strcmp(modo, "cair")) { encher(7, t); cair(t); }
    int erros = 0;
    for (int r = 0; r < n; r++) {
        encher((uint32_t)r, t);
        carregar(t, s);
        for (int k = 0; k < 8; k++) t[24 + k] = t[8 + k] + t[16 + k];   /* ymm3 = ymm1 + ymm2 */
        erros += memcmp(t, s, sizeof t) != 0;
    }
    if (h) { libera = strcmp(modo, "espera") != 0; WaitForSingleObject(h, INFINITE); }
    FILE *f = fopen("alvo.txt", "w");
    fprintf(f, "%d %d\n", n, erros);
    fclose(f);
    return erros != 0;
}
