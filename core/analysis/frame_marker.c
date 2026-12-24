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

/* One of SHOWS_FRAME, also under a wrapper's name made by adding a suffix after '_' or '@'
   (a `%define SDL_RenderPresent SDL_RenderPresent_sysv` turns every call into the
   wrapper's; stdcall decorations end in "@8"). */
static Str shown_by(Str name) {
    for (size_t i = 0; i < sizeof SHOWS_FRAME / sizeof SHOWS_FRAME[0]; i++) {
        Str shows = str_from_cstr(SHOWS_FRAME[i]);
        if (str_equal(name, shows)
            || (name.length > shows.length + 1 && str_starts_with(name, shows)
                && (name.data[shows.length] == '_' || name.data[shows.length] == '@'))) {
            return name;
        }
    }
    return (Str){ 0 };
}

static bool goes_back(Str word) {
    return (word.length >= 2 && word.data[0] == 'j') || str_starts_with(word, STR_LIT("loop"));
}

/* `a` comes before `b` in the order of preference. */
static bool is_preferred(const FrameMarker *a, const FrameMarker *b) {
    bool a_shows = a->shown.length > 0, b_shows = b->shown.length > 0;
    return a_shows != b_shows ? a_shows : a->span > b->span;
}

static bool same_site(NasmPosition a, NasmPosition b) {
    return a.line == b.line && str_equal(a.file, b.file);
}

void frame_marker_candidates(const Program *program, Arena *arena, Vec *out) {
    vec_init(out, arena, sizeof(FrameMarker));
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
                /* a jump back to the start of another function (`jmp LoadLevel` at the end of
                   GameLoop) restarts that function; it is not a loop of the code between */
                if (unit->owners[label] != unit->owners[statement]) {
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
                FrameMarker found = { .is_found = true, .site = program_site(program, u, label),
                                      .label = name, .shown = shown, .span = p - from };
                /* one entry per label: its widest jump back (and a call that shows a frame
                   anywhere in it) */
                size_t at = 0;
                while (at < out->count
                       && !same_site(((FrameMarker *)vec_at(out, at))->site, found.site)) {
                    at++;
                }
                if (at == out->count) {
                    *(FrameMarker *)vec_push(out) = found;
                } else if (is_preferred(&found, vec_at(out, at))) {
                    *(FrameMarker *)vec_at(out, at) = found;
                }
            }
        }
    }
    /* stable insertion sort: equal loops keep the order of the code */
    FrameMarker *items = out->items;
    for (size_t i = 1; i < out->count; i++) {
        FrameMarker moving = items[i];
        size_t j = i;
        while (j > 0 && is_preferred(&moving, &items[j - 1])) {
            items[j] = items[j - 1];
            j--;
        }
        items[j] = moving;
    }
}

FrameMarker frame_marker_suggest(const Program *program) {
    Arena scratch;
    arena_init(&scratch, 4096);
    Vec all;
    frame_marker_candidates(program, &scratch, &all);
    FrameMarker best = all.count > 0 ? *(FrameMarker *)vec_at(&all, 0) : (FrameMarker){ 0 };
    arena_free(&scratch);
    return best;
}
