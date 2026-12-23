/*
 * analysis/frame_marker.h — the frame marker TimeFlow suggests for a project (phase FX3b).
 *
 * TimeFlow counts frames as passes through one line of the program (the frame marker) and
 * ties the window captures to them. The usual choice is the main loop: a label that a jump
 * further down goes back to. Among the loops of the project's code (a jump, conditional or
 * not, or a LOOP, back to a label of the same section and of the same function: a jump to
 * the start of another function is not a loop), the suggestion is the widest one that calls
 * a function that shows a frame (SDL_RenderPresent, SwapBuffers and the like, also under a
 * wrapper's name such as SDL_RenderPresent_sysv); when no loop does, the widest one that
 * calls anything. None when the code has no loop.
 */
#pragma once

#include "analysis/program.h"
#include "base/str.h"

typedef struct {
    bool is_found;
    NasmPosition site;          /* the label's line (absolute file) */
    Str label;
    Str shown;                  /* the function that shows a frame; empty for the fallback */
} FrameMarker;

FrameMarker frame_marker_suggest(const Program *program);
