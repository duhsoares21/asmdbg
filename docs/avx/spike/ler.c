/* CM8a: ler.exe PID TID [REPETICOES]: estado estendido de uma thread de outro processo, em JSON.
   Nao suspende a thread: quem a mantem parada e o depurador. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static void hex(const char *nome, const void *dados, int quantos, int tamanho) {
    const uint8_t *b = dados;
    printf(", \"%s\": [", nome);
    for (int i = 0; b && i < quantos; i++) {
        printf("%s\"", i ? ", " : "");
        for (int k = tamanho - 1; k >= 0; k--) printf("%02x", b[i * tamanho + k]);
        printf("\"");
    }
    printf("]");
}
static int falhou(const char *onde) {
    printf("{\"erro\": \"%s\", \"codigo\": %lu}\n", onde, GetLastError());
    return 1;
}
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    DWORD tid = strtoul(argv[2], nullptr, 0);
    int n = argc > 3 ? atoi(argv[3]) : 1;
    DWORD64 ligados = GetEnabledXStateFeatures();
    DWORD64 pedidos = ligados & (XSTATE_MASK_AVX | XSTATE_MASK_AVX512);
    DWORD flags = CONTEXT_ALL | CONTEXT_XSTATE, tamanho = 0;
    InitializeContext(nullptr, flags, nullptr, &tamanho);
    void *memoria = malloc(tamanho);
    memset(memoria, 0xAA, tamanho);     /* para reconhecer o que o Windows nao escreveu */
    CONTEXT *c = nullptr;
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (int i = 0; i < n; i++) {
        if (!InitializeContext(memoria, flags, &c, &tamanho)) return falhou("InitializeContext");
        if (!SetXStateFeaturesMask(c, pedidos)) return falhou("SetXStateFeaturesMask");
        HANDLE t = OpenThread(THREAD_GET_CONTEXT, FALSE, tid);
        if (!t) return falhou("OpenThread");
        if (!GetThreadContext(t, c)) return falhou("GetThreadContext");
        CloseHandle(t);
    }
    QueryPerformanceCounter(&b);
    DWORD64 presentes = 0;
    if (!GetXStateFeaturesMask(c, &presentes)) return falhou("GetXStateFeaturesMask");
    DWORD bytes[8] = { 0 };
    void *sse = LocateXStateFeature(c, XSTATE_LEGACY_SSE, &bytes[1]);
    void *avx = LocateXStateFeature(c, XSTATE_AVX, &bytes[2]);
    void *k = LocateXStateFeature(c, XSTATE_AVX512_KMASK, &bytes[5]);
    void *zmm_h = LocateXStateFeature(c, XSTATE_AVX512_ZMM_H, &bytes[6]);
    void *zmm = LocateXStateFeature(c, XSTATE_AVX512_ZMM, &bytes[7]);
    printf("{\"ligados\": %llu, \"presentes\": %llu, \"tamanho\": %lu, \"us\": %.2f, \"rip\": %llu, "
           "\"bytes\": [%lu, %lu, %lu, %lu, %lu]",
           ligados, presentes, tamanho, (b.QuadPart - a.QuadPart) * 1e6 / f.QuadPart / n, c->Rip,
           bytes[1], bytes[2], bytes[5], bytes[6], bytes[7]);
    hex("xmm", sse, 16, 16);
    hex("ymm_h", avx, 16, 16);
    hex("k", k, 8, 8);
    hex("zmm_h", zmm_h, 16, 32);
    hex("zmm16", zmm, 16, 64);
    /* O que acontece ao pedir o que a CPU nao tem? */
    InitializeContext(memoria, flags, &c, &tamanho);
    SetLastError(0);
    BOOL ok = SetXStateFeaturesMask(c, XSTATE_MASK_AVX | XSTATE_MASK_AVX512);
    printf(", \"pedir_avx512\": [%d, %lu]}\n", ok, GetLastError());
}
