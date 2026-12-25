/* O programa gravado da FX6: cada frame pinta a janela inteira com o número do frame
 * (vermelho = frame & 255, verde = frame >> 8, azul = 128), como examples/timeflowgui, e publica
 * a hora em que o frame começou e a hora em que acabou de pintar.
 *
 *     alvo NOME gdi|d3d|d3dsync|sdl|sdlsync|cobre FPS TRABALHO_MS SEGUNDOS [topo]
 *
 * sdl = SDL_Renderer do SDL3 (SDL3.dll ao lado do .exe), como os jogos do usuário; "sync" = vsync.
 * TRABALHO_MS = espera ativa entre o topo do frame e a pintura (a "lógica do jogo").
 * topo = janela sempre visível, por cima das outras (sem roubar o foco).
 * cobre = só uma janela sempre no topo, sobre a do programa. */
#define COBJMACROS
#define INITGUID
#include "shared.h"

#include <d3d11.h>
#include <dxgi1_3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND window;
static ID3D11DeviceContext *context;
static IDXGISwapChain1 *chain;
static ID3D11Device *device;

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void start_d3d(void) {
    D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device,
                      NULL, &context);
    IDXGIFactory2 *factory = NULL;
    CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&factory);
    DXGI_SWAP_CHAIN_DESC1 desc = { .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = { 1, 0 },
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2,
        .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD };
    IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)device, window, &desc, NULL, NULL,
                                         &chain);
}

static void paint_d3d(unsigned frame, int sync) {
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *view = NULL;
    IDXGISwapChain1_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back);
    ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &view);
    float color[4] = { (float)(frame & 255) / 255.0f, (float)((frame >> 8) & 255) / 255.0f,
                       128.0f / 255.0f, 1.0f };
    ID3D11DeviceContext_ClearRenderTargetView(context, view, color);
    ID3D11RenderTargetView_Release(view);
    ID3D11Texture2D_Release(back);
    IDXGISwapChain1_Present(chain, (UINT)sync, 0);
}

/* SDL3 sem cabeçalhos: só as funções usadas */
static struct {
    bool (*Init)(uint32_t);
    void *(*OpenWindow)(const char *, int, int, uint64_t);
    bool (*SetWindowPosition)(void *, int, int);
    bool (*ShowWindow)(void *);
    void *(*CreateRenderer)(void *, const char *);
    const char *(*GetRendererName)(void *);
    bool (*SetRenderVSync)(void *, int);
    bool (*SetRenderDrawColor)(void *, uint8_t, uint8_t, uint8_t, uint8_t);
    bool (*RenderClear)(void *);
    bool (*RenderPresent)(void *);
    void (*PumpEvents)(void);
    uint32_t (*GetWindowProperties)(void *);
    void *(*GetPointerProperty)(uint32_t, const char *, void *);
} sdl;
static void *renderer;

static void start_sdl(int is_top, int sync) {
    HMODULE library = LoadLibraryA("SDL3.dll");
#define LOAD(name) *(void **)&sdl.name = (void *)GetProcAddress(library, "SDL_" #name)
    LOAD(Init);
    *(void **)&sdl.OpenWindow = (void *)GetProcAddress(library, "SDL_CreateWindow");
    LOAD(SetWindowPosition); LOAD(ShowWindow); LOAD(CreateRenderer);
    LOAD(GetRendererName); LOAD(SetRenderVSync); LOAD(SetRenderDrawColor); LOAD(RenderClear);
    LOAD(RenderPresent); LOAD(PumpEvents); LOAD(GetWindowProperties); LOAD(GetPointerProperty);
    sdl.Init(0x20);
    void *own = sdl.OpenWindow("asmdbg FX6", 540, 800,
                                 0x8 | 0x80000000u | (is_top ? 0x10000 : 0));  /* oculta, sem foco */
    sdl.SetWindowPosition(own, 60, 60);
    sdl.ShowWindow(own);
    renderer = sdl.CreateRenderer(own, NULL);
    sdl.SetRenderVSync(renderer, sync);
    fprintf(stderr, "SDL: %s\n", sdl.GetRendererName(renderer));
    window = sdl.GetPointerProperty(sdl.GetWindowProperties(own), "SDL.window.win32.hwnd", NULL);
}

static void paint_sdl(unsigned frame) {
    sdl.SetRenderDrawColor(renderer, (uint8_t)frame, (uint8_t)(frame >> 8), 128, 255);
    sdl.RenderClear(renderer);
    sdl.RenderPresent(renderer);
}

static void paint_gdi(unsigned frame) {
    HDC dc = GetDC(window);
    RECT client;
    GetClientRect(window, &client);
    HBRUSH brush = CreateSolidBrush(RGB(frame & 255, (frame >> 8) & 255, 128));
    FillRect(dc, &client, brush);
    DeleteObject(brush);
    ReleaseDC(window, dc);
    GdiFlush();
}

int main(int argc, char **argv) {
    if (argc < 6) {
        return 2;
    }
    Shared *shared = shared_open(argv[1]);
    const char *mode = argv[2];
    int is_cover = strcmp(mode, "cobre") == 0;
    int is_d3d = strncmp(mode, "d3d", 3) == 0;
    int is_sdl = strncmp(mode, "sdl", 3) == 0;
    int sync = strstr(mode, "sync") != NULL;
    int is_top = is_cover || (argc > 6 && strcmp(argv[6], "topo") == 0);
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    double fps = atof(argv[3]);
    int64_t period = fps > 0 ? (int64_t)((double)frequency.QuadPart / fps) : 0;
    int64_t work = (int64_t)(atof(argv[4]) * (double)frequency.QuadPart / 1000.0);
    int64_t end = qpc() + (int64_t)(atof(argv[5]) * (double)frequency.QuadPart);
    SetProcessDPIAware();
    WNDCLASSW type = { .lpfnWndProc = window_proc, .hInstance = GetModuleHandleW(NULL),
                       .lpszClassName = is_cover ? L"fx6cobre" : L"fx6alvo",
                       .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    RegisterClassW(&type);
    RECT size = { 0, 0, 540, 800 };
    if (is_cover) {
        size.right = 700;
        size.bottom = 950;
    }
    AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
    int at = is_cover ? 20 : 60;
    if (is_sdl) {
        start_sdl(is_top, sync);
    } else {
        window = CreateWindowExW(WS_EX_NOACTIVATE | (is_top ? WS_EX_TOPMOST : 0), type.lpszClassName,
                                 L"asmdbg FX6", WS_OVERLAPPEDWINDOW, at, at, size.right - size.left,
                                 size.bottom - size.top, NULL, NULL, type.hInstance, NULL);
        ShowWindow(window, SW_SHOWNOACTIVATE);
        UpdateWindow(window);
    }
    if (is_d3d) {
        start_d3d();
    }
    timeBeginPeriod(1);
    if (!is_cover) {
        shared->window = (uint64_t)(uintptr_t)window;
    }
    int64_t next = qpc();
    for (unsigned frame = 1; qpc() < end; frame++) {
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&message);
        }
        if (is_cover) {
            Sleep(10);
            continue;
        }
        int64_t began = qpc();
        shared->began[frame % FRAMES_KEPT] = began;
        MemoryBarrier();
        shared->frames = frame;
        while (qpc() - began < work) {
            YieldProcessor();
        }
        if (is_sdl) {
            sdl.PumpEvents();
            paint_sdl(frame);
        } else if (is_d3d) {
            paint_d3d(frame, sync);
        } else {
            paint_gdi(frame);
        }
        shared->shown[frame % FRAMES_KEPT] = qpc();
        MemoryBarrier();
        shared->painted = frame;
        if (period > 0) {
            next += period;
            if (qpc() > next + period) {
                next = qpc();
            }
            while (qpc() < next) {
                Sleep(next - qpc() > frequency.QuadPart / 500 ? 1 : 0);
            }
        }
    }
    return 0;
}
