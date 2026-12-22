/*
 * analysis/frame_marker.c — see frame_marker.h.
 */
#include "analysis/frame_marker.h"

#include <string.h>

/* Functions that put a finished frame on the screen. */
static const char *const SHOWS_FRAME[] = {
    "SDL_RenderPresent", "SDL_GL_SwapWindow", "SDL_UpdateWindowSurface", "SwapBuffers",
    "wglSwapBuffers",    "glfwSwapBuffers",   "eglSwapBuffers",
};

static Str shown_by(Str name) {
    for (size_t i = 0; i < sizeof SHOWS_FRAME / sizeof SHOWS_FRAME[0]; i++) {
        if (str_equal(name, str_from_cstr(SHOWS_FRAME[i]))) {
            return name;
        }
    }
    return (Str){ 0 };
}

static bool goes_back(Str word) {
    return (word.length >= 2 && word.data[0] == 'j') || str_starts_with(word, STR_LIT("loop"));
}

FrameMarker frame_marker_suggest(const Program *program) {
    FrameMarker best = { 0 };
    size_t best_span = 0;
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *unit = program_unit(program, u);
        for (size_t s = 0; s < unit->sections.count; s++) {
            const ProgramSection *section = vec_at(&unit->sections, s);
            for (size_t p = 0; p < section->statements.count; p++) {
                size_t statement = *(size_t *)vec_at(&section->statements, p);
                const NasmOperation *jump = program_instruction(program, u, statement);
                if (jump == nullptr || !goes_back(jump->word)) {
                    continue;
                }
                Str name = program_branch_symbol(jump);
                size_t label = name.length > 0 ? program_code_label(program, u, name)
                                               : PROGRAM_NONE;
                if (label == PROGRAM_NONE || unit->places[label].section != s
                    || unit->places[label].position >= p) {
                    continue;
                }
                size_t from = unit->places[label].position;
                bool has_call = false;
                Str shown = { 0 };
                for (size_t q = from; q < p; q++) {
                    size_t inner = *(size_t *)vec_at(&section->statements, q);
                    const NasmOperation *call = program_instruction(program, u, inner);
                    if (call == nullptr || !str_equal(call->word, STR_LIT("call"))) {
                        continue;
                    }
                    has_call = true;
                    Str found = shown_by(program_branch_symbol(call));
                    shown = shown.length > 0 ? shown : found;
                }
                if (!has_call) {
                    continue;
                }
                size_t span = p - from;
                bool is_better = !best.is_found
                                 || (shown.length > 0) > (best.shown.length > 0)
                                 || ((shown.length > 0) == (best.shown.length > 0)
                                     && span > best_span);
                if (is_better) {
                    best = (FrameMarker){ .is_found = true,
                                          .site = program_site(program, u, label),
                                          .label = name, .shown = shown };
                    best_span = span;
                }
            }
        }
    }
    return best;
}
