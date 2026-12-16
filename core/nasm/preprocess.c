/*
 * nasm/preprocess.c — running `nasm -E` and tracing its lines back. See preprocess.h.
 *
 * Tracing the lines of a macro expansion to the call is the delicate part. The lines of a
 * %macro body wait in `pending` until the next line outside any body shows where the
 * expansion ended; then they all get the same site: the first known macro call at or after
 * the `anchor` (the last place seen outside a body) and before the place where the text
 * resumed. Without a known call, the anchor itself is the site.
 *
 * Calls one after another, with no line in between, need one more rule: NASM opens each
 * expansion with a marker into the body, so a marker that goes back to (or repeats) a body
 * line of the macro already pending starts a new expansion, the next call.
 */
#include "nasm/preprocess.h"

#include <stdio.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "base/process.h"
#include "nasm/overlay.h"
#include "nasm/text.h"

/* ------------------------------------------------------------------ markers */

typedef struct {
    int line;
    int step;
    Str file;                   /* empty when the marker names none */
} LineMarker;

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static size_t skip_spaces(Str text, size_t at) {
    while (at < text.length && nasm_is_space(text.data[at])) {
        at += 1;
    }
    return at;
}

static size_t read_int(Str text, size_t at, int *value) {
    *value = 0;
    while (at < text.length && is_digit(text.data[at])) {
        *value = *value * 10 + (text.data[at] - '0');
        at += 1;
    }
    return at;
}

/* "%line N", "%line N+M" or "%line N+M file". */
static bool parse_marker(Str line, LineMarker *marker) {
    if (!str_starts_with(line, STR_LIT("%line"))) {
        return false;
    }
    size_t at = 5;
    size_t after_spaces = skip_spaces(line, at);
    if (after_spaces == at || after_spaces == line.length || !is_digit(line.data[after_spaces])) {
        return false;
    }
    at = read_int(line, after_spaces, &marker->line);
    marker->step = 1;
    if (at < line.length && line.data[at] == '+' && at + 1 < line.length
        && is_digit(line.data[at + 1])) {
        at = read_int(line, at + 1, &marker->step);
    }
    Str rest = str_slice(line, at, line.length);
    if (nasm_trim(rest).length == 0) {
        marker->file = (Str){ 0 };
        return true;
    }
    if (!nasm_is_space(rest.data[0])) {
        return false;
    }
    marker->file = nasm_trim(rest);
    return true;
}

/* A marker's file name as a full path: quotes removed, relative to `cwd`. */
static Str resolve_marker_file(Arena *arena, Str name, Str cwd) {
    name = nasm_trim(name);
    if (name.length >= 2 && name.data[0] == name.data[name.length - 1]
        && (name.data[0] == '"' || name.data[0] == '\'')) {
        name = str_slice(name, 1, name.length - 1);
    }
    return file_full_path(arena, file_join(arena, cwd, name));
}

/* ------------------------------------------------------------------ tracing */

typedef struct {
    Arena *arena;
    const NasmDirectiveScan *scan;
    Vec *out;                       /* NasmLine */
    Vec pending;                    /* size_t: body lines waiting for their call */
    const NasmMacro *last_macro;    /* the macro of the last pending line, if any */
    NasmPosition last_body;         /* and that line's position */
    bool has_anchor;
    NasmPosition anchor;
    Map resolved_files;             /* marker text -> full path (Str *) */
} Tracer;

/* The first macro call in the anchor's file at or after the anchor and, when the text
   resumes in the same file, before `resume`. */
static bool find_call(const Tracer *tracer, const NasmPosition *resume, int *line) {
    bool found = false;
    int best = 0;
    const Vec *calls = &tracer->scan->invocations;
    for (size_t i = 0; i < calls->count; i++) {
        const NasmPosition *call = vec_at(calls, i);
        if (file_same_path(call->file, tracer->anchor.file) && call->line >= tracer->anchor.line
            && (!found || call->line < best)) {
            best = call->line;
            found = true;
        }
    }
    if (!found) {
        return false;
    }
    if (resume != nullptr && file_same_path(resume->file, tracer->anchor.file)
        && best >= resume->line) {
        return false;
    }
    *line = best;
    return true;
}

/* Gives the pending body lines their site; `resume` is where the text resumed, if known.
   Returns false when nothing was pending. */
static bool flush(Tracer *tracer, const NasmPosition *resume, NasmPosition *site) {
    tracer->last_macro = nullptr;
    if (tracer->pending.count == 0) {
        return false;
    }
    NasmLine *lines = tracer->out->items;
    size_t first_pending = *(size_t *)vec_at(&tracer->pending, 0);
    NasmPosition chosen = tracer->has_anchor ? tracer->anchor
                          : resume != nullptr ? *resume : lines[first_pending].position;
    int call_line;
    if (tracer->has_anchor && find_call(tracer, resume, &call_line)) {
        chosen = (NasmPosition){ tracer->anchor.file, call_line };
    }
    for (size_t i = 0; i < tracer->pending.count; i++) {
        NasmLine *line = &lines[*(size_t *)vec_at(&tracer->pending, i)];
        line->site = chosen;
        line->is_expansion = true;
    }
    tracer->pending.count = 0;
    tracer->anchor = chosen;
    tracer->has_anchor = true;
    if (site != nullptr) {
        *site = chosen;
    }
    return true;
}

static Str marker_file(Tracer *tracer, Str name, Str cwd) {
    Str *known = map_get(&tracer->resolved_files, name);
    if (known == nullptr) {
        known = arena_alloc(tracer->arena, sizeof *known);
        *known = resolve_marker_file(tracer->arena, name, cwd);
        map_put(&tracer->resolved_files, name, known);
    }
    return *known;
}

Vec nasm_trace_lines(Arena *arena, Str text, Str source, Str cwd,
                     const NasmDirectiveScan *scan) {
    Vec out;
    vec_init(&out, arena, sizeof(NasmLine));
    Tracer tracer = { .arena = arena, .scan = scan, .out = &out };
    vec_init(&tracer.pending, arena, sizeof(size_t));
    map_init(&tracer.resolved_files, arena);
    NasmPosition current = { file_full_path(arena, source), 1 };
    int step = 1;

    size_t at = 0;
    Str raw;
    while (nasm_next_line(text, &at, &raw)) {
        LineMarker marker;
        if (parse_marker(raw, &marker)) {
            current.line = marker.line;
            step = marker.step;
            if (marker.file.length > 0) {
                current.file = marker_file(&tracer, marker.file, cwd);
            }
            const NasmMacro *macro = nasm_macro_at(scan, current);
            if (macro == nullptr) {
                flush(&tracer, &current, nullptr);
                tracer.anchor = current;
                tracer.has_anchor = true;
            } else if (tracer.last_macro == macro && file_same_path(tracer.last_body.file, current.file)
                       && current.line <= tracer.last_body.line) {
                NasmPosition site;
                if (flush(&tracer, nullptr, &site)) {
                    tracer.anchor = (NasmPosition){ site.file, site.line + 1 };
                }
            }
            continue;
        }

        const NasmMacro *macro = nasm_macro_at(scan, current);
        if (macro != nullptr) {
            *(NasmLine *)vec_push(&out) = (NasmLine){ .text = raw, .position = current,
                                                      .site = current, .is_expansion = true };
            *(size_t *)vec_push(&tracer.pending) = out.count - 1;
            tracer.last_macro = macro;
            tracer.last_body = current;
        } else {
            flush(&tracer, &current, nullptr);
            *(NasmLine *)vec_push(&out) = (NasmLine){ .text = raw, .position = current,
                                                      .site = current, .is_expansion = step == 0 };
            tracer.anchor = current;
            tracer.has_anchor = true;
        }
        current.line += step;
    }
    flush(&tracer, nullptr, nullptr);
    return out;
}

/* ------------------------------------------------------------------ reconciling %if */

static Str position_key(Arena *arena, Str file, int line) {
    Str key = str_format(arena, "%d:%.*s", line, STR_PRINT(file));
    char *folded = (char *)key.data;
    for (size_t i = 0; i < key.length; i++) {
        char c = folded[i];
        folded[i] = c == '/' ? '\\' : (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    return key;
}

void nasm_reconcile(Arena *arena, NasmPreprocessed *result) {
    /* Sites of the lines nasm -E emitted with code on them. */
    Map emitted;
    map_init(&emitted, arena);
    for (size_t i = 0; i < result->lines.count; i++) {
        const NasmLine *line = vec_at(&result->lines, i);
        if (nasm_trim(line->text).length > 0) {
            map_put(&emitted, position_key(arena, line->site.file, line->site.line), (void *)line);
        }
    }

    /* A file included twice has one branch per inclusion at the same place, and the output
       only says whether SOME inclusion emitted it: a guard %ifndef X is active the first
       time and inactive the second. */
    Map active_siblings;
    map_init(&active_siblings, arena);
    NasmDirectiveScan *scan = &result->scan;
    for (size_t i = 0; i < scan->branches.count; i++) {
        NasmBranch *branch = vec_at(&scan->branches, i);
        if (branch->is_active == NASM_YES) {
            map_put(&active_siblings, position_key(arena, branch->file, branch->start), branch);
        }
    }

    for (size_t i = 0; i < scan->branches.count; i++) {
        NasmBranch *branch = vec_at(&scan->branches, i);
        if (branch->content.count == 0) {
            continue;
        }
        bool observed = false;
        for (size_t j = 0; j < branch->content.count && !observed; j++) {
            int line = *(int *)vec_at(&branch->content, j);
            observed = map_get(&emitted, position_key(arena, branch->file, line)) != nullptr;
        }
        NasmMaybe seen = observed ? NASM_YES : NASM_NO;
        if (branch->is_active == NASM_UNKNOWN) {
            branch->is_active = seen;
        } else if (branch->is_active != seen) {
            if (branch->is_active == NASM_NO && observed
                && map_get(&active_siblings, position_key(arena, branch->file, branch->start))) {
                continue;
            }
            *(NasmConflict *)vec_push(&result->conflicts) = (NasmConflict){
                .file = branch->file, .line = branch->start,
                .predicted = branch->is_active == NASM_YES, .observed = observed };
            branch->is_active = seen;
        }
    }

    for (size_t i = 0; i < scan->directives.count; i++) {
        NasmDirective *directive = vec_at(&scan->directives, i);
        if (directive->is_active == NASM_UNKNOWN && directive->branch >= 0) {
            const NasmBranch *branch = vec_at(&scan->branches, (size_t)directive->branch);
            directive->is_active = branch->is_active;
        }
    }
}

/* ------------------------------------------------------------------ running nasm -E */

static bool run_nasm_e(Arena *arena, const NasmUnit *unit, ProcessOutput *output, Error *error) {
    NasmMaterialized source;
    if (!nasm_overlay_materialize(arena, unit->overlay, unit->source, &source, error)) {
        return false;
    }
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    *(Str *)vec_push(&arguments) = STR_LIT("-E");
    Vec flags = nasm_unit_arguments(arena, unit);
    for (size_t i = 0; i < flags.count; i++) {
        *(Str *)vec_push(&arguments) = *(Str *)vec_at(&flags, i);
    }
    for (size_t i = 0; i < source.extra_arguments.count; i++) {
        *(Str *)vec_push(&arguments) = *(Str *)vec_at(&source.extra_arguments, i);
    }
    *(Str *)vec_push(&arguments) = source.source;
    ProcessCommand command = {
        .program = unit->nasm,
        .arguments = arguments.items,
        .argument_count = arguments.count,
        .working_directory = unit->cwd,
    };
    bool has_run = process_run(arena, &command, output, error);
    nasm_overlay_release(&source);
    if (!has_run) {
        return false;
    }
    output->standard_output = nasm_overlay_restore_paths(arena, &source, output->standard_output);
    output->standard_error = nasm_overlay_restore_paths(arena, &source, output->standard_error);
    if (output->exit_code != 0) {
        error_set(error, "nasm -E falhou em %.*s:\n%.*s", STR_PRINT(unit->source),
                  STR_PRINT(nasm_trim(output->standard_error)));
        return false;
    }
    return true;
}

bool nasm_preprocess(Arena *arena, const NasmUnit *unit, NasmPreprocessed *result,
                     Error *error) {
    *result = (NasmPreprocessed){ .unit = unit };
    vec_init(&result->conflicts, arena, sizeof(NasmConflict));
    if (!nasm_scan_directives(arena, unit, &result->scan, error)) {
        return false;
    }
    ProcessOutput output;
    if (!run_nasm_e(arena, unit, &output, error)) {
        return false;
    }
    result->standard_error = output.standard_error;
    result->lines = nasm_trace_lines(arena, output.standard_output, unit->source, unit->cwd,
                                     &result->scan);
    nasm_reconcile(arena, result);
    return true;
}
