/*
 * base/window_capture.h — images of another process's window, taken from outside it.
 *
 * The TimeFlow shows the screen of a recorded x86-64 program (phase FX3b) without touching
 * the program: asmdbg finds its main window and receives its images from Windows
 * (base/window_stream.h) or, where that is not available, asks Windows for the window's content with
 * PrintWindow(PW_CLIENTONLY | PW_RENDERFULLCONTENT). Measured (docs/timeflow/MEDICAO2.md):
 * it is the only way to ask that gives the right image for windows drawn with Direct3D (SDL);
 * BitBlt and a plain PrintWindow give black; about 11 ms per capture, with no effect on the
 * program's frame rate at 30 or 60 captures a second.
 *
 * Images are 32-bit BGRA, top row first, `width * 4` bytes per row (the client area in
 * physical pixels: the capturing thread is made DPI aware).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *window;               /* HWND; nullptr: none found */
    void *dc;                   /* memory DC and DIB section, kept while the size is the same */
    void *bitmap;
    void *old_bitmap;
    uint8_t *pixels;
    int width;
    int height;
} WindowCapture;

/* Makes the calling thread see windows in physical pixels (call once per thread). */
void window_capture_thread_setup(void);

/* Looks for the main window of process `process_id`: a visible top-level window without
   owner, not a console, the largest one. False when it has none (yet). */
bool window_capture_find(WindowCapture *capture, uint32_t process_id);

/* Whether the window found is still there. */
bool window_capture_is_alive(const WindowCapture *capture);

/* Captures the client area into capture->pixels (width x height). False when the window
   is gone, minimized (empty client area) or the capture failed. */
bool window_capture_grab(WindowCapture *capture);

void window_capture_close(WindowCapture *capture);
