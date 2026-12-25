/*
 * nasm/shows_frame.h — the functions by which a program puts its picture on the screen.
 *
 * Two users: the frame marker TimeFlow suggests (analysis/frame_marker) looks for the loop
 * that shows a frame, and the instrumenters (timeflow/x64_emit) note the moment such a call
 * returns, which says which frame a captured image can already show.
 */
#pragma once

#include "base/str.h"

/* Puts a finished frame on the screen (SDL_RenderPresent, SwapBuffers and the like), also
   under a wrapper's name made by adding a suffix after '_' or '@' (a `%define
   SDL_RenderPresent SDL_RenderPresent_sysv` turns every call into the wrapper's; stdcall
   decorations end in "@8"). */
bool shows_frame(Str function);

/* shows_frame, or a GDI function that draws or ends drawing: a program that paints its window
   itself has no single call for a finished frame, and the last of these in a frame is it. */
bool paints_window(Str function);
