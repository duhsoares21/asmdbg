/* Exemplo do TimeFlow x86-64 com janela: a janela (Win32/GDI) e o ritmo dos frames.
 *
 *     timeflowgui [fps] [frames]     fps: frames por segundo (0 = sem espera); frames: 0 = ate fechar
 *
 * Cada frame pinta a janela inteira com a cor do numero do frame: vermelho = frame & 255,
 * verde = (frame >> 8) & 255, azul = 128. Assim uma captura da janela diz qual frame mostra. */
#include <stdlib.h>

#include <windows.h>

void run_frames(int frames);

static HWND window;
static unsigned current;
static LARGE_INTEGER next_frame;
static LONGLONG frame_ticks;

static COLORREF color_of(unsigned frame) {
    return RGB(frame & 255, (frame >> 8) & 255, 128);
}

static void fill(HDC dc, unsigned frame) {
    RECT client;
    GetClientRect(window, &client);
    HBRUSH brush = CreateSolidBrush(color_of(frame));
    FillRect(dc, &client, brush);
    DeleteObject(brush);
}

unsigned paint_frame(unsigned frame) {
    current = frame;
    HDC dc = GetDC(window);
    fill(dc, frame);
    ReleaseDC(window, dc);
    GdiFlush();
    return frame;
}

int pump_messages(void) {
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            return 0;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 1;
}

void wait_frame(void) {
    if (frame_ticks == 0) {
        return;
    }
    next_frame.QuadPart += frame_ticks;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart > next_frame.QuadPart + frame_ticks) {
        next_frame = now;           /* atrasou demais: nao tenta recuperar */
    }
    while (now.QuadPart < next_frame.QuadPart) {
        LONGLONG left = next_frame.QuadPart - now.QuadPart;
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        Sleep(left > frequency.QuadPart / 500 ? 1 : 0);
        QueryPerformanceCounter(&now);
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        fill(dc, current);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

int main(int argc, char **argv) {
    int fps = argc > 1 ? atoi(argv[1]) : 60;
    int frames = argc > 2 ? atoi(argv[2]) : 0;
    SetProcessDPIAware();
    WNDCLASSW type = { 0 };
    type.lpfnWndProc = window_proc;
    type.hInstance = GetModuleHandleW(NULL);
    type.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    type.lpszClassName = L"timeflowgui";
    RegisterClassW(&type);
    RECT size = { 0, 0, 320, 240 };
    AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
    window = CreateWindowExW(0, L"timeflowgui", L"TimeFlow - exemplo com janela",
                             WS_OVERLAPPEDWINDOW, 60, 60, size.right - size.left,
                             size.bottom - size.top, NULL, NULL, type.hInstance, NULL);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    UpdateWindow(window);
    if (fps > 0) {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        frame_ticks = frequency.QuadPart / fps;
        QueryPerformanceCounter(&next_frame);
    }
    run_frames(frames);
    return 0;
}
