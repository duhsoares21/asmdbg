/* Memória compartilhada entre alvo.c (o programa gravado) e captura.c (a medição da FX6). */
#pragma once
#include <stdint.h>
#include <windows.h>

#define FRAMES_KEPT 65536u      /* mais do que qualquer medição faz */

typedef struct {
    volatile uint64_t window;               /* HWND, depois de criada */
    volatile uint64_t frames;               /* o frame em curso (1 = o primeiro) */
    volatile uint64_t painted;              /* o último já pintado/apresentado */
    volatile int64_t began[FRAMES_KEPT];    /* QPC no topo do frame (o marcador do TimeFlow) */
    volatile int64_t shown[FRAMES_KEPT];    /* QPC logo depois de pintar/apresentar */
} Shared;

static inline int64_t qpc(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

static inline Shared *shared_open(const char *name) {
    HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                    sizeof(Shared), name);
    return map == NULL ? NULL : MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared));
}
