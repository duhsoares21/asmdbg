/*
 * analysis/includes.c — what each unit includes, and which included files put code or data
 * in the units.
 */
#include "analysis/includes.h"

#include <stdlib.h>

#include "base/file.h"
#include "nasm/overlay.h"

/* The lines of a file without comments and blanks. */
static Vec logical_lines(Arena *arena, const NasmOverlay *overlay, Str path) {
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    Str text;
    Error error;
    if (!nasm_overlay_read(arena, overlay, path, &text, &error)) {
        return lines;
    }
    size_t start = 0;
    while (start <= text.length) {
        size_t end = start;
        while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
            end += 1;
        }
        Str line = str_slice(text, start, end);
        size_t comment;
        if (str_find(line, STR_LIT(";"), &comment)) {
            line = str_slice(line, 0, comment);
        }
        line = str_trim(line);
        if (line.length > 0) {
            *(Str *)vec_push(&lines) = line;
        }
        if (end == text.length) {
            break;
        }
        start = end + 1;
        if (text.data[end] == '\r' && start < text.length && text.data[start] == '\n') {
            start += 1;
        }
    }
    return lines;
}

static bool starts_with_word(Arena *arena, Str line, const char *word) {
    return str_starts_with(str_lower(arena, line), str_from_cstr(word));
}

/* %ifndef X / %define X at the top and %endif at the bottom. */
static bool is_guarded(Arena *arena, const NasmOverlay *overlay, Str path) {
    Vec lines = logical_lines(arena, overlay, path);
    if (lines.count < 3) {
        return false;
    }
    Str first = *(Str *)vec_at(&lines, 0);
    Str second = *(Str *)vec_at(&lines, 1);
    Str last = *(Str *)vec_at(&lines, lines.count - 1);
    /* %ifndef\s+(\S+)$ */
    if (!starts_with_word(arena, first, "%ifndef") || first.length == 7
        || !str_is_space(first.data[7])) {
        return false;
    }
    Str guard = str_trim(str_slice(first, 7, first.length));
    for (size_t i = 0; i < guard.length; i++) {
        if (str_is_space(guard.data[i])) {
            return false;
        }
    }
    /* %define\s+GUARD\b, ignoring case */
    if (!starts_with_word(arena, second, "%define") || second.length == 7
        || !str_is_space(second.data[7])) {
        return false;
    }
    size_t at = 7;
    while (at < second.length && str_is_space(second.data[at])) {
        at += 1;
    }
    Str rest = str_lower(arena, str_slice(second, at, second.length));
    if (!str_starts_with(rest, str_lower(arena, guard))
        || !str_is_word_boundary(rest, guard.length)) {
        return false;
    }
    return starts_with_word(arena, last, "%endif");
}

/* The guard name for a file: its name with non-word characters as '_', in upper case. */
static Str guard_name(Arena *arena, Str path) {
    Str name = file_name_of(path);
    char *out = arena_alloc(arena, name.length + 1);
    for (size_t i = 0; i < name.length; i++) {
        char c = name.data[i];
        out[i] = !str_is_word_char(c) ? '_' : (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    return (Str){ out, name.length };
}

typedef struct {
    Str path;
    Vec sites;                  /* NasmPosition: every %include of it */
    Vec contributions;          /* Contribution: units it put code or data in */
} Include;

typedef struct {
    size_t unit;
    size_t statement;
} Contribution;

static Include *find_include(Vec *includes, Str path) {
    for (size_t i = 0; i < includes->count; i++) {
        Include *include = vec_at(includes, i);
        if (file_same_path(include->path, path)) {
            return include;
        }
    }
    return nullptr;
}

/* Path order, as Windows paths compare: part by part, ignoring case. */
static int compare_includes(const void *a, const void *b) {
    Str x = ((const Include *)a)->path;
    Str y = ((const Include *)b)->path;
    size_t i = 0;
    size_t j = 0;
    while (i < x.length && j < y.length) {
        char cx = x.data[i] == '/' ? '\\' : x.data[i];
        char cy = y.data[j] == '/' ? '\\' : y.data[j];
        cx = cx >= 'A' && cx <= 'Z' ? (char)(cx - 'A' + 'a') : cx;
        cy = cy >= 'A' && cy <= 'Z' ? (char)(cy - 'A' + 'a') : cy;
        if (cx != cy) {
            /* The end of a part comes before any other character. */
            if (cx == '\\') {
                return -1;
            }
            if (cy == '\\') {
                return 1;
            }
            return (unsigned char)cx < (unsigned char)cy ? -1 : 1;
        }
        i += 1;
        j += 1;
    }
    return (i < x.length) - (j < y.length);
}

/* A file the unit includes, by position in `seen` (Str paths of this unit). */
static size_t seen_count(const Vec *seen, Str path) {
    size_t count = 0;
    for (size_t s = 0; s < seen->count; s++) {
        count += file_same_path(*(Str *)vec_at(seen, s), path);
    }
    return count;
}

void includes_check(const Program *program, FindingList *findings) {
    Arena *arena = program->arena;
    Vec includes;               /* Include */
    vec_init(&includes, arena, sizeof(Include));
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = program_unit(program, u)->table;
        const NasmDirectiveScan *scan = &table->preprocessed->scan;
        Vec seen;               /* Str: each %include of this unit */
        vec_init(&seen, arena, sizeof(Str));
        Vec first_sites;        /* NasmPosition, parallel to seen */
        vec_init(&first_sites, arena, sizeof(NasmPosition));
        for (size_t d = 0; d < scan->directives.count; d++) {
            const NasmDirective *directive = vec_at(&scan->directives, d);
            if (!str_equal(directive->name, STR_LIT("include")) || directive->is_active != NASM_YES
                || directive->target.length == 0) {
                continue;
            }
            Str target = file_full_path(arena, directive->target);
            size_t before = seen_count(&seen, target);
            NasmPosition first = directive->position;
            for (size_t s = 0; s < seen.count && before > 0; s++) {
                if (file_same_path(*(Str *)vec_at(&seen, s), target)) {
                    first = *(NasmPosition *)vec_at(&first_sites, s);
                    break;
                }
            }
            *(Str *)vec_push(&seen) = target;
            *(NasmPosition *)vec_push(&first_sites) = first;
            Include *include = find_include(&includes, target);
            if (include == nullptr) {
                include = vec_push(&includes);
                include->path = target;
                vec_init(&include->sites, arena, sizeof(NasmPosition));
                vec_init(&include->contributions, arena, sizeof(Contribution));
            }
            *(NasmPosition *)vec_push(&include->sites) = directive->position;
            if (before == 1 && !is_guarded(arena, program->project->overlay, target)) {
                Str guard = guard_name(arena, target);
                Str name = file_name_of(target);
                FindingLocation previous = program_location(program, first);
                Str message = str_format(
                    arena,
                    "%.*s e incluido de novo aqui (1a vez em %.*s:%d) e nao tem guarda, entao "
                    "struc, equ e macros dele sao definidos duas vezes; corrija em %.*s (nao "
                    "neste %%include): envolva todo o conteudo dele com %%ifndef %.*s + "
                    "%%define %.*s antes da primeira linha de codigo e %%endif depois da ultima "
                    "(%.*s so marca que o arquivo ja foi incluido; nao e usado em outro lugar)",
                    STR_PRINT(name), STR_PRINT(previous.file), previous.line, STR_PRINT(name),
                    STR_PRINT(guard), STR_PRINT(guard), STR_PRINT(guard));
                Finding *finding = finding_new(arena, "INC001",
                                               program_location(program, directive->position),
                                               message, (Str){ 0 });
                *(FindingLocation *)vec_push(&finding->related) = previous;
                finding->subject = name;
                finding_list_add(findings, finding);
            }
        }
        Str source = file_full_path(arena, table->preprocessed->unit->source);
        for (size_t i = 0; i < table->statements.count; i++) {
            const NasmStatement *statement = vec_at(&table->statements, i);
            NasmOpKind kind = statement->op.kind;
            if (kind != NASM_OP_INSTRUCTION && kind != NASM_OP_DATA && kind != NASM_OP_RESERVE) {
                continue;
            }
            Str section = i < table->placement.count
                              ? ((NasmPlacement *)vec_at(&table->placement, i))->section
                              : (Str){ 0 };
            if (section.length == 0 || str_equal(section, NASM_ABSOLUTE_SECTION)) {
                continue;   /* struc fields and [absolute]: take no room in the unit */
            }
            Str file = file_full_path(arena, statement->line->site.file);
            if (file_same_path(file, source) || seen_count(&seen, file) == 0) {
                continue;
            }
            Include *include = find_include(&includes, file);
            bool is_listed = false;
            for (size_t c = 0; c < include->contributions.count && !is_listed; c++) {
                is_listed = ((Contribution *)vec_at(&include->contributions, c))->unit == u;
            }
            if (!is_listed) {
                *(Contribution *)vec_push(&include->contributions) = (Contribution){ u, i };
            }
        }
    }
    qsort(includes.items, includes.count, sizeof(Include), compare_includes);
    for (size_t n = 0; n < includes.count; n++) {
        const Include *include = vec_at(&includes, n);
        if (include->contributions.count < 2) {
            continue;
        }
        const Contribution *first = vec_at(&include->contributions, 0);
        const NasmSymbolTable *table = program_unit(program, first->unit)->table;
        const NasmStatement *statement = vec_at(&table->statements, first->statement);
        Str name = file_name_of(include->path);
        Str message = str_format(
            arena,
            "%.*s define %s e e incluido por %zu unidades: cada uma recebe uma copia propria "
            "(alteracoes numa nao aparecem nas outras; um global duplicado nao linka); defina "
            "uma vez num .asm e deixe no include so extern/equ/struc/macros",
            STR_PRINT(name), statement->op.kind == NASM_OP_INSTRUCTION ? "codigo" : "dados",
            include->contributions.count);
        Finding *finding = finding_new(arena, "INC002",
                                       program_location(program, statement->line->site),
                                       message, (Str){ 0 });
        for (size_t s = 0; s < include->sites.count; s++) {
            *(FindingLocation *)vec_push(&finding->related) = program_location(
                program, *(NasmPosition *)vec_at(&include->sites, s));
        }
        finding->subject = name;
        finding_list_add(findings, finding);
    }
}
