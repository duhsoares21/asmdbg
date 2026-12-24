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
    size_t span;                /* statements from the label to the jump back (FX4e) */
} FrameMarker;

FrameMarker frame_marker_suggest(const Program *program);

/* Every loop with calls the suggestion chooses from, one per label (its widest jump back), in
   the order of preference: loops that call a function that shows a frame first, then the
   widest first. The first one is frame_marker_suggest's (phase FX4e: the selector of the
   Gravar options lists them). Fills `out` (FrameMarker, arena-backed). */
void frame_marker_candidates(const Program *program, Arena *arena, Vec *out);
