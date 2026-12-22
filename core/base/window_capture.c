/*
 * base/window_capture.c — see window_capture.h.
 */
#include "base/window_capture.h"

#include <string.h>

/* SetThreadDpiAwarenessContext exists from Windows 10 on. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#include <windows.h>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

void window_capture_thread_setup(void) {
    (void)SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

typedef struct {
    DWORD process_id;
    HWND best;
    LONG best_area;
} FindState;

static bool is_console(HWND window) {
    wchar_t name[64];
    int length = GetClassNameW(window, name, 64);
    return length > 0 && (wcscmp(name, L"ConsoleWindowClass") == 0
                          || wcscmp(name, L"PseudoConsoleWindow") == 0);
}

static BOOL CALLBACK consider_window(HWND window, LPARAM parameter) {
    FindState *state = (FindState *)parameter;
    DWORD owner_process = 0;
    GetWindowThreadProcessId(window, &owner_process);
    if (owner_process != state->process_id || !IsWindowVisible(window)
        || GetWindow(window, GW_OWNER) != nullptr || is_console(window)) {
        return TRUE;
    }
    RECT client;
    if (!GetClientRect(window, &client)) {
        return TRUE;
    }
    LONG area = (client.right - client.left) * (client.bottom - client.top);
    if (state->best == nullptr || area > state->best_area) {
        state->best = window;
        state->best_area = area;
    }
    return TRUE;
}

bool window_capture_find(WindowCapture *capture, uint32_t process_id) {
    FindState state = { .process_id = process_id };
    EnumWindows(consider_window, (LPARAM)&state);
    if (state.best == nullptr) {
        return false;
    }
    capture->window = state.best;
    return true;
}

bool window_capture_is_alive(const WindowCapture *capture) {
    return capture->window != nullptr && IsWindow(capture->window);
}

static void release_bitmap(WindowCapture *capture) {
    if (capture->dc != nullptr) {
        SelectObject(capture->dc, capture->old_bitmap);
        DeleteObject(capture->bitmap);
        DeleteDC(capture->dc);
    }
    capture->dc = nullptr;
    capture->bitmap = nullptr;
    capture->old_bitmap = nullptr;
    capture->pixels = nullptr;
    capture->width = 0;
    capture->height = 0;
}

static bool make_bitmap(WindowCapture *capture, int width, int height) {
    release_bitmap(capture);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (dc == nullptr) {
        return false;
    }
    BITMAPINFO info = { 0 };
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;          /* top row first */
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr) {
        DeleteDC(dc);
        return false;
    }
    capture->dc = dc;
    capture->bitmap = bitmap;
    capture->old_bitmap = SelectObject(dc, bitmap);
    capture->pixels = bits;
    capture->width = width;
    capture->height = height;
    return true;
}

bool window_capture_grab(WindowCapture *capture) {
    if (!window_capture_is_alive(capture)) {
        return false;
    }
    RECT client;
    if (!GetClientRect(capture->window, &client)) {
        return false;
    }
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) {
        return false;
    }
    if ((width != capture->width || height != capture->height)
        && !make_bitmap(capture, width, height)) {
        return false;
    }
    GdiFlush();
    return PrintWindow(capture->window, capture->dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
}

void window_capture_close(WindowCapture *capture) {
    release_bitmap(capture);
    capture->window = nullptr;
}
