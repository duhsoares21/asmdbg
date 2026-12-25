/*
 * base/window_stream.h — the images of another process's window as Windows composes them
 * (Windows Graphics Capture, Windows 10 1903 and later; phase FX6b).
 *
 * Windows hands over an image each time the window changes, also when it is behind others,
 * without asking the program anything. Measured (docs/timeflow/MEDICAO6.md): 0.7 ms per
 * image against 15 ms of PrintWindow (base/window_capture.h), which stays for the systems and
 * graphics cards where this is not available.
 *
 * Images are 32-bit BGRA, top row first, `width * 4` bytes per row, of the client area. The
 * calling thread must see windows in physical pixels (window_capture_thread_setup), and the
 * same thread opens, reads and closes the stream.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct WindowStream WindowStream;

/* Starts receiving the images of `window` (HWND); nullptr when Windows cannot give them. The
   border Windows draws around a captured window is turned off where it can be (Windows 11). */
WindowStream *window_stream_open(void *window);

/* Waits at most `seconds` for an image newer than the last one this function announced.
   `*arrived` gets the moment it came (clock_counter). An image not read before the next one
   comes is replaced by it. */
bool window_stream_wait(WindowStream *stream, double seconds, uint64_t *arrived);

typedef enum : uint8_t {
    WINDOW_STREAM_READ,
    WINDOW_STREAM_SKIPPED,      /* nothing to read: the window was minimized or changed size,
                                   and the next image will do */
    WINDOW_STREAM_LOST,         /* the graphics device is gone: close the stream */
} WindowStreamResult;

typedef struct {
    const uint8_t *pixels;      /* valid until the next read or the close */
    int width;
    int height;
    uint64_t arrived;           /* when this image came (it may be newer than the announced) */
} WindowImage;

/* Takes the last image that arrived. */
WindowStreamResult window_stream_read(WindowStream *stream, WindowImage *image);

void window_stream_close(WindowStream *stream);
