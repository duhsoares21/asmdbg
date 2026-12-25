/* FX6: captura a janela de alvo.c de outro processo e diz, por imagem, que frame ela mostra.
 *
 *     captura NOME wgc|pw TAXA SEGUNDOS SAIDA.csv [semborda|comborda] [INTERVALO_MS]
 *
 * TAXA 0 = toda imagem que o Windows entregar. Uma linha por imagem no .csv: pedida, chegada e
 * pronta (QPC), hora informada pelo Windows (100 ns; 0 no PrintWindow), frame mostrado (-1: sem
 * a cor do alvo), frame em curso na volta, os quatro cantos iguais ao meio. Resumo em JSON na
 * saída padrão. */
#define COBJMACROS
#define INITGUID
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#define NTDDI_VERSION 0x0A00000C
#include "shared.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <powrprof.h>
#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <winstring.h>

#define W(name) __x_ABI_CWindows_CGraphics_CCapture_CI##name
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice WinrtDevice;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DSurface WinrtSurface;
typedef __FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectable
    ArrivedHandler;
typedef __FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectableVtbl
    ArrivedVtbl;

DEFINE_GUID(IID_DxgiAccess, 0xA9B3D012, 0x3DF2, 0x4EE3, 0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1);
DEFINE_GUID(IID_Agile, 0x94ea2b94, 0xe9cc, 0x49e0, 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90);
DEFINE_GUID(GUID_DISPLAY, 0x6fe69556, 0x704a, 0x47a0, 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47);

/* o mingw não traz estes dois nomes no powrprof.h */
#ifndef DEVICE_NOTIFY_CALLBACK
#define DEVICE_NOTIFY_CALLBACK 2
#endif
typedef struct {
    ULONG(CALLBACK *callback)(PVOID, ULONG, PVOID);
    PVOID context;
} PowerSubscription;

/* IGraphicsCaptureSession5 (Windows 11 24H2): o mingw ainda não a conhece */
DEFINE_GUID(IID_Session5, 0x67c0ea62, 0x1f85, 0x5061, 0x92, 0x5a, 0x23, 0x9b, 0xe0, 0xac, 0x09, 0xcb);
typedef struct Session5 Session5;
typedef struct {
    void *inspectable[6];
    HRESULT(STDMETHODCALLTYPE *get_MinUpdateInterval)(Session5 *, INT64 *);
    HRESULT(STDMETHODCALLTYPE *put_MinUpdateInterval)(Session5 *, INT64);
} Session5Vtbl;
struct Session5 {
    Session5Vtbl *lpVtbl;
};

typedef struct DxgiAccess DxgiAccess;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(DxgiAccess *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(DxgiAccess *);
    ULONG(STDMETHODCALLTYPE *Release)(DxgiAccess *);
    HRESULT(STDMETHODCALLTYPE *GetInterface)(DxgiAccess *, REFIID, void **);
} DxgiAccessVtbl;
struct DxgiAccess {
    DxgiAccessVtbl *lpVtbl;
};

static HANDLE arrived;
static volatile LONG display_state = -1;        /* 0 desligada, 1 ligada, 2 escurecida */
static LARGE_INTEGER frequency;
static uint8_t *pixels;                          /* a área do cliente, BGRA */
static int width, height;

static double milliseconds(int64_t ticks) {
    return (double)ticks * 1000.0 / (double)frequency.QuadPart;
}

static void check(HRESULT result, const char *what) {
    if (FAILED(result)) {
        printf("{\"erro\": \"%s\", \"hr\": \"%08lx\"}\n", what, (unsigned long)result);
        exit(1);
    }
}

static ULONG CALLBACK on_power(PVOID context, ULONG type, PVOID setting) {
    (void)context;
    if (type == PBT_POWERSETTINGCHANGE) {
        display_state = (LONG)((POWERBROADCAST_SETTING *)setting)->Data[0];
    }
    return 0;
}

static unsigned idle_ms(void) {
    LASTINPUTINFO info = { .cbSize = sizeof info };
    GetLastInputInfo(&info);
    return GetTickCount() - info.dwTime;
}

/* ---- FrameArrived ---- */
static HRESULT STDMETHODCALLTYPE handler_query(ArrivedHandler *self, REFIID id, void **out) {
    if (IsEqualGUID(id, &IID_IUnknown) || IsEqualGUID(id, &IID_Agile)
        || IsEqualGUID(id, &IID___FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectable)) {
        *out = self;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE handler_ref(ArrivedHandler *self) {
    (void)self;
    return 1;
}
static HRESULT STDMETHODCALLTYPE handler_invoke(ArrivedHandler *self, W(Direct3D11CaptureFramePool) *pool,
                                                IInspectable *args) {
    (void)self;
    (void)pool;
    (void)args;
    SetEvent(arrived);
    return S_OK;
}
static ArrivedVtbl handler_vtbl = { handler_query, handler_ref, handler_ref, handler_invoke };
static ArrivedHandler handler = { &handler_vtbl };

static void factory(const wchar_t *name, REFIID id, void **out) {
    HSTRING text;
    check(WindowsCreateString(name, (UINT32)wcslen(name), &text), "string");
    check(RoGetActivationFactory(text, id, out), "fabrica");
    WindowsDeleteString(text);
}

static int shown_frame(int *corners) {
    const uint32_t *all = (const uint32_t *)pixels;
    uint32_t middle = all[(size_t)(height / 2) * width + width / 2] & 0xFFFFFF;
    /* 12 pontos para dentro: o Windows 11 arredonda os cantos de baixo */
    uint32_t c[4] = { all[0], all[width - 1], all[(size_t)(height - 1) * width + 12],
                      all[(size_t)(height - 1) * width + width - 13] };
    *corners = 0;
    for (int i = 0; i < 4; i++) {
        *corners += (c[i] & 0xFFFFFF) == middle;
    }
    if ((middle & 255) != 128) {
        return -1;
    }
    return (int)((middle >> 16) & 255) + 256 * (int)((middle >> 8) & 255);
}

/* A tela em volta da janela, num .bmp: mostra se o Windows desenhou a borda de captura. */
static void save_surroundings(HWND window, const char *path) {
    RECT box;
    DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &box, sizeof box);
    int w = box.right - box.left + 40, h = box.bottom - box.top + 40;
    HDC screen = GetDC(NULL);
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = w, .biHeight = -h,
                                       .biPlanes = 1, .biBitCount = 32 } };
    void *bits;
    SelectObject(memory, CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0));
    BitBlt(memory, 0, 0, w, h, screen, box.left - 20, box.top - 20, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    BITMAPFILEHEADER head = { .bfType = 0x4D42, .bfOffBits = 14 + 40,
                              .bfSize = 54 + (DWORD)(w * h * 4) };
    FILE *out = fopen(path, "wb");
    fwrite(&head, 14, 1, out);
    fwrite(&info.bmiHeader, 40, 1, out);
    fwrite(bits, 4, (size_t)w * h, out);
    fclose(out);
    ReleaseDC(NULL, screen);
}

int main(int argc, char **argv) {
    if (argc < 6) {
        return 2;
    }
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QueryPerformanceFrequency(&frequency);
    timeBeginPeriod(1);
    Shared *shared = shared_open(argv[1]);
    int is_wgc = strcmp(argv[2], "wgc") == 0;
    double rate = atof(argv[3]);
    double seconds = atof(argv[4]);
    int without_border = argc > 6 && strcmp(argv[6], "semborda") == 0;
    PowerSubscription power = { on_power, NULL };
    HPOWERNOTIFY registration;
    PowerSettingRegisterNotification(&GUID_DISPLAY, DEVICE_NOTIFY_CALLBACK, &power, &registration);
    for (int i = 0; i < 300 && shared->frames < 5; i++) {
        Sleep(10);
    }
    HWND window = (HWND)(uintptr_t)shared->window;
    RECT client;
    if (!GetClientRect(window, &client)) {
        printf("{\"erro\": \"sem janela\"}\n");
        return 1;
    }
    width = client.right;
    height = client.bottom;

    HDC dc = NULL;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    ID3D11Texture2D *staging = NULL;
    W(Direct3D11CaptureFramePool) *pool = NULL;
    W(GraphicsCaptureSession) *session = NULL;
    HRESULT border_result = E_NOTIMPL, interval_result = E_NOTIMPL;
    INT64 interval_before = -1;
    int64_t setup = qpc();
    if (is_wgc) {
        check(RoInitialize(RO_INIT_MULTITHREADED), "RoInitialize");
        check(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context), "D3D11");
        IDXGIDevice *dxgi;
        check(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi), "IDXGIDevice");
        HRESULT(WINAPI *wrap)(IDXGIDevice *, IInspectable **) =
            (void *)GetProcAddress(GetModuleHandleA("d3d11.dll"), "CreateDirect3D11DeviceFromDXGIDevice");
        IInspectable *inspectable;
        check(wrap(dxgi, &inspectable), "dispositivo WinRT");
        WinrtDevice *winrt;
        check(IInspectable_QueryInterface(inspectable,
              &IID___x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice, (void **)&winrt),
              "IDirect3DDevice");
        IGraphicsCaptureItemInterop *interop;
        factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", &IID_IGraphicsCaptureItemInterop,
                (void **)&interop);
        W(GraphicsCaptureItem) *item;
        check(IGraphicsCaptureItemInterop_CreateForWindow(interop, window,
              &IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem, (void **)&item),
              "CreateForWindow");
        __x_ABI_CWindows_CGraphics_CSizeInt32 size;
        check(item->lpVtbl->get_Size(item, &size), "tamanho");
        W(Direct3D11CaptureFramePoolStatics2) *statics;
        factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool",
                &IID___x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePoolStatics2,
                (void **)&statics);
        check(statics->lpVtbl->CreateFreeThreaded(statics, winrt, DXGI_FORMAT_B8G8R8A8_UNORM, 2, size,
                                                  &pool), "pool");
        arrived = CreateEventW(NULL, FALSE, FALSE, NULL);
        EventRegistrationToken token;
        check(pool->lpVtbl->add_FrameArrived(pool, &handler, &token), "FrameArrived");
        check(pool->lpVtbl->CreateCaptureSession(pool, item, &session), "sessao");
        W(GraphicsCaptureSession2) *second;
        if (SUCCEEDED(session->lpVtbl->QueryInterface(session,
                &IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession2, (void **)&second))) {
            second->lpVtbl->put_IsCursorCaptureEnabled(second, FALSE);
        }
        W(GraphicsCaptureSession3) *third;
        if (without_border && SUCCEEDED(session->lpVtbl->QueryInterface(session,
                &IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession3, (void **)&third))) {
            border_result = third->lpVtbl->put_IsBorderRequired(third, FALSE);
        }
        Session5 *fifth;
        if (SUCCEEDED(session->lpVtbl->QueryInterface(session, &IID_Session5, (void **)&fifth))) {
            fifth->lpVtbl->get_MinUpdateInterval(fifth, &interval_before);
            if (argc > 7) {
                interval_result = fifth->lpVtbl->put_MinUpdateInterval(
                    fifth, (INT64)(atof(argv[7]) * 10000.0));
            }
        }
        D3D11_TEXTURE2D_DESC desc = { .Width = (UINT)width, .Height = (UINT)height, .MipLevels = 1,
            .ArraySize = 1, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = { 1, 0 },
            .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ };
        check(ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging), "staging");
        pixels = malloc((size_t)width * height * 4);
        check(session->lpVtbl->StartCapture(session), "StartCapture");
    } else {
        dc = CreateCompatibleDC(NULL);
        BITMAPINFO info = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = width,
            .biHeight = -height, .biPlanes = 1, .biBitCount = 32 } };
        SelectObject(dc, CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0));
    }

    FILE *out = fopen(argv[5], "w");
    fprintf(out, "pedida,chegada,pronta,hora100ns,mostra,emcurso,cantos\n");
    FILETIME ignored, kernel0, user0, kernel1, user1;
    GetProcessTimes(GetCurrentProcess(), &ignored, &ignored, &kernel0, &user0);
    unsigned idle_start = idle_ms();
    LONG display_start = display_state;
    int64_t start = qpc();
    int64_t end = start + (int64_t)(seconds * (double)frequency.QuadPart);
    int64_t period = rate > 0 ? (int64_t)((double)frequency.QuadPart / rate) : 0;
    int64_t next = start;
    uint64_t first_frame = shared->frames;
    double first_ms = -1;
    int images = 0, failures = 0, discarded = 0;
    uint64_t last_asked = 0;
    while (qpc() < end) {
        int64_t asked, got, reported = 0;
        if (is_wgc) {
            WaitForSingleObject(arrived, 20);
            W(Direct3D11CaptureFrame) *frame = NULL;
            while (SUCCEEDED(pool->lpVtbl->TryGetNextFrame(pool, &frame)) && frame != NULL) {
                got = asked = qpc();
                if (first_ms < 0) {
                    first_ms = milliseconds(got - setup);
                }
                /* antes da hora: devolve sem copiar (meio período de folga não muda a média) */
                if (period > 0 && got < next) {
                    discarded++;
                    frame->lpVtbl->Release(frame);
                    frame = NULL;
                    continue;
                }
                next = next + period > got ? next + period : got + period;
                __x_ABI_CWindows_CFoundation_CTimeSpan time;
                frame->lpVtbl->get_SystemRelativeTime(frame, &time);
                reported = time.Duration;
                WinrtSurface *surface;
                frame->lpVtbl->get_Surface(frame, &surface);
                DxgiAccess *access;
                surface->lpVtbl->QueryInterface(surface, &IID_DxgiAccess, (void **)&access);
                ID3D11Texture2D *texture;
                access->lpVtbl->GetInterface(access, &IID_ID3D11Texture2D, (void **)&texture);
                RECT box;
                POINT origin = { 0, 0 };
                DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &box, sizeof box);
                ClientToScreen(window, &origin);
                UINT left = (UINT)(origin.x - box.left), top = (UINT)(origin.y - box.top);
                D3D11_BOX part = { left, top, 0, left + (UINT)width, top + (UINT)height, 1 };
                ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)staging, 0, 0, 0, 0,
                                                          (ID3D11Resource *)texture, 0, &part);
                D3D11_MAPPED_SUBRESOURCE mapped;
                HRESULT is_mapped = ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0,
                                                            D3D11_MAP_READ, 0, &mapped);
                if (SUCCEEDED(is_mapped)) {
                    for (int y = 0; y < height; y++) {
                        memcpy(pixels + (size_t)y * width * 4,
                               (uint8_t *)mapped.pData + (size_t)y * mapped.RowPitch, (size_t)width * 4);
                    }
                    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
                }
                ID3D11Texture2D_Release(texture);
                access->lpVtbl->Release(access);
                surface->lpVtbl->Release(surface);
                frame->lpVtbl->Release(frame);
                frame = NULL;
                int64_t ready = qpc();
                uint64_t running = shared->frames;
                if (FAILED(is_mapped)) {
                    failures++;
                    continue;
                }
                int corners;
                int shown = shown_frame(&corners);
                images++;
                fprintf(out, "%lld,%lld,%lld,%lld,%d,%llu,%d\n", (long long)asked, (long long)got,
                        (long long)ready, (long long)reported, shown, (unsigned long long)running, corners);
            }
        } else {
            /* como timeflow_capture.c: na hora, e só se há frame novo */
            int64_t now = qpc();
            if (now < next) {
                Sleep(1);
                continue;
            }
            next = next + period > now ? next + period : now + period;
            if (shared->frames == last_asked) {
                discarded++;
                if (period == 0) {
                    Sleep(1);
                }
                continue;
            }
            asked = qpc();
            BOOL is_grabbed = PrintWindow(window, dc, PW_CLIENTONLY | 2);
            got = qpc();
            uint64_t running = shared->frames;
            last_asked = running;
            if (!is_grabbed) {
                failures++;
                continue;
            }
            GdiFlush();
            if (first_ms < 0) {
                first_ms = milliseconds(got - setup);
            }
            int corners;
            int shown = shown_frame(&corners);
            images++;
            fprintf(out, "%lld,%lld,%lld,0,%d,%llu,%d\n", (long long)asked, (long long)got,
                    (long long)got, shown, (unsigned long long)running, corners);
        }
    }
    double spent = milliseconds(qpc() - start) / 1000.0;
    uint64_t frames = shared->frames - first_frame;
    GetProcessTimes(GetCurrentProcess(), &ignored, &ignored, &kernel1, &user1);
    double cpu = ((double)(((uint64_t)kernel1.dwHighDateTime << 32 | kernel1.dwLowDateTime)
                           - ((uint64_t)kernel0.dwHighDateTime << 32 | kernel0.dwLowDateTime))
                  + (double)(((uint64_t)user1.dwHighDateTime << 32 | user1.dwLowDateTime)
                             - ((uint64_t)user0.dwHighDateTime << 32 | user0.dwLowDateTime))) / 1e7;
    fclose(out);
    char name[1024];
    snprintf(name, sizeof name, "%s.bmp", argv[5]);
    save_surroundings(window, name);
    snprintf(name, sizeof name, "%s.frames", argv[5]);
    out = fopen(name, "w");
    for (uint64_t i = 1; i <= shared->painted && i < FRAMES_KEPT; i++) {
        fprintf(out, "%llu,%lld,%lld\n", (unsigned long long)i, (long long)shared->began[i],
                (long long)shared->shown[i]);
    }
    fclose(out);
    printf("{\"imagens\": %d, \"falhas\": %d, \"descartadas\": %d, \"segundos\": %.3f, "
           "\"fps_alvo\": %.1f, \"cpu_pct\": %.2f, \"primeira_ms\": %.1f, \"ociosa_s\": [%.1f, %.1f], "
           "\"tela\": [%ld, %ld], \"semborda_hr\": \"%08lx\", \"intervalo_antes\": %lld, \"intervalo_hr\": \"%08lx\", \"freq\": %lld}\n",
           images, failures, discarded, spent, (double)frames / spent, cpu / spent * 100.0, first_ms,
           idle_start / 1000.0, idle_ms() / 1000.0, (long)display_start, (long)display_state,
           (unsigned long)border_result, (long long)interval_before,
           (unsigned long)interval_result, (long long)frequency.QuadPart);
    return 0;
}
