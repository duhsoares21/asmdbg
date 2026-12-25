/*
 * nasm/shows_frame.c — see shows_frame.h.
 */
#include "nasm/shows_frame.h"

static const char *const SHOWS_FRAME[] = {
    "SDL_RenderPresent", "SDL_GL_SwapWindow", "SDL_UpdateWindowSurface", "SwapBuffers",
    "wglSwapBuffers",    "glfwSwapBuffers",   "eglSwapBuffers",
};

static const char *const PAINTS_WINDOW[] = {
    "GdiFlush", "ReleaseDC", "EndPaint", "BitBlt", "StretchBlt", "StretchDIBits",
    "SetDIBitsToDevice",
};

bool shows_frame(Str function) {
    for (size_t i = 0; i < sizeof SHOWS_FRAME / sizeof SHOWS_FRAME[0]; i++) {
        Str shows = str_from_cstr(SHOWS_FRAME[i]);
        if (str_equal(function, shows)
            || (function.length > shows.length + 1 && str_starts_with(function, shows)
                && (function.data[shows.length] == '_' || function.data[shows.length] == '@'))) {
            return true;
        }
    }
    return false;
}

bool paints_window(Str function) {
    for (size_t i = 0; i < sizeof PAINTS_WINDOW / sizeof PAINTS_WINDOW[0]; i++) {
        if (str_equal(function, str_from_cstr(PAINTS_WINDOW[i]))) {
            return true;
        }
    }
    return shows_frame(function);
}
