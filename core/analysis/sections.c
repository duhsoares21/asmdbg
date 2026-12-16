/*
 * analysis/sections.c — section directives against the content they hold, and one real
 * assembly per unit.
 */
#include "analysis/sections.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/process.h"
#include "nasm/overlay.h"

constexpr uint32_t ASSEMBLY_TIMEOUT_MS = 120'000;

/* The exit code Python reported for an assembly that ran out of time. */
constexpr int64_t TIMED_OUT = -9;

static const char *const COFF_FORMATS[] = { "win32", "win64", "coff", nullptr };
static const char *const COFF_KNOWN[] = {
    ".text", ".data", ".rdata", ".bss", ".pdata", ".xdata", nullptr,
};
static const char *const COFF_ATTRIBUTES[] = {
    "code", "text", "data", "rdata", "bss", "info", nullptr,
};

static bool is_one_of(Str word, const char *const *words) {
    for (const char *const *w = words; *w != nullptr; w++) {
        if (str_equal(word, str_from_cstr(*w))) {
            return true;
        }
    }
    return false;
}

/* The words of `text`, split on white space. */
static Vec split_words(Arena *arena, Str text) {
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    size_t at = 0;
    while (at < text.length) {
        while (at < text.length && str_is_space(text.data[at])) {
            at += 1;
        }
        size_t end = at;
        while (end < text.length && !str_is_space(text.data[end])) {
            end += 1;
        }
        if (end > at) {
            *(Str *)vec_push(&words) = str_slice(text, at, end);
        }
        at = end;
    }
    return words;
}

/* A section directive: its name (.text when absent) and its attributes in lower case. */
typedef struct {
    Str name;
    Vec attributes;             /* Str */
} SectionDirective;

static bool is_section_directive(const NasmOperation *op) {
    return op->kind == NASM_OP_DIRECTIVE
           && (str_equal(op->word, STR_LIT("section")) || str_equal(op->word, STR_LIT("segment")));
}

static SectionDirective read_section(Arena *arena, const NasmOperation *op) {
    Vec words = split_words(arena, op->args);
    SectionDirective section = { .name = STR_LIT(".text") };
    vec_init(&section.attributes, arena, sizeof(Str));
    if (words.count > 0) {
        section.name = *(Str *)vec_at(&words, 0);
    }
    for (size_t w = 1; w < words.count; w++) {
        *(Str *)vec_push(&section.attributes) = str_lower(arena, *(Str *)vec_at(&words, w));
    }
    return section;
}

/* Whether a COFF section is code: an unknown name with no type attribute is. */
static bool is_coff_code(const SectionDirective *section) {
    bool has_type = false;
    bool says_code = false;
    for (size_t a = 0; a < section->attributes.count; a++) {
        Str attribute = *(Str *)vec_at(&section->attributes, a);
        size_t equals;
        Str key = str_find(attribute, STR_LIT("="), &equals) ? str_slice(attribute, 0, equals)
                                                              : attribute;
        has_type |= is_one_of(key, COFF_ATTRIBUTES);
        says_code |= str_equal(attribute, STR_LIT("code")) || str_equal(attribute, STR_LIT("text"));
    }
    if (has_type) {
        return says_code;
    }
    return str_equal(section->name, STR_LIT(".text")) || !is_one_of(section->name, COFF_KNOWN);
}

typedef struct {
    const Program *program;
    Arena *arena;
    FindingList *findings;
} Sections;

static const NasmSymbolTable *table_of(const Sections *sections, size_t unit) {
    return program_unit(sections->program, unit)->table;
}

static const NasmUnit *nasm_unit_of(const Sections *sections, size_t unit) {
    return table_of(sections, unit)->preprocessed->unit;
}

/* The section a statement was placed in; empty when none. */
static Str placed_section(const NasmSymbolTable *table, size_t statement) {
    if (statement >= table->placement.count) {
        return (Str){ 0 };
    }
    return ((NasmPlacement *)vec_at(&table->placement, statement))->section;
}

static bool takes_room(Str section) {
    return section.length > 0 && !str_equal(section, NASM_ABSOLUTE_SECTION);
}

static bool is_content(NasmOpKind kind) {
    return kind == NASM_OP_INSTRUCTION || kind == NASM_OP_DATA || kind == NASM_OP_RESERVE;
}

static bool has_name(const Vec *names, Str name) {
    for (size_t n = 0; n < names->count; n++) {
        if (str_equal(*(Str *)vec_at(names, n), name)) {
            return true;
        }
    }
    return false;
}

static void add_name(Vec *names, Str name) {
    if (!has_name(names, name)) {
        *(Str *)vec_push(names) = name;
    }
}

/* ------------------------------------------------------------------ SEC001 */

static void check_unknown_coff(Sections *sections) {
    const Program *program = sections->program;
    Arena *arena = sections->arena;
    Map reported;               /* "line:file" */
    map_init(&reported, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        Str format = nasm_unit_of(sections, u)->format;
        if (!is_one_of(format, COFF_FORMATS)) {
            continue;
        }
        const NasmSymbolTable *table = table_of(sections, u);
        Vec has_code;           /* Str: sections with instructions */
        Vec has_data;           /* Str: sections with data or reservations */
        vec_init(&has_code, arena, sizeof(Str));
        vec_init(&has_data, arena, sizeof(Str));
        for (size_t i = 0; i < table->statements.count; i++) {
            const NasmStatement *statement = vec_at(&table->statements, i);
            Str section = placed_section(table, i);
            if (statement->op.kind == NASM_OP_INSTRUCTION) {
                add_name(&has_code, section);
            } else if (statement->op.kind == NASM_OP_DATA
                       || statement->op.kind == NASM_OP_RESERVE) {
                add_name(&has_data, section);
            }
        }
        for (size_t i = 0; i < table->statements.count; i++) {
            const NasmStatement *statement = vec_at(&table->statements, i);
            if (!is_section_directive(&statement->op) || statement->line->is_expansion) {
                continue;
            }
            SectionDirective section = read_section(arena, &statement->op);
            Str name = section.name;
            if (str_equal(name, STR_LIT(".text")) || !is_coff_code(&section)
                || has_name(&has_code, name) || !has_name(&has_data, name)) {
                continue;
            }
            FindingLocation place = program_location(program, statement->line->site);
            Str key = str_format(arena, "%d:%.*s", place.line, STR_PRINT(place.file));
            if (map_get(&reported, key) != nullptr) {
                continue;
            }
            map_put(&reported, key, (void *)1);
            Str low = str_lower(arena, name);
            bool is_data = str_starts_with(low, STR_LIT(".data"))
                           || str_starts_with(low, STR_LIT("data"))
                           || str_starts_with(low, STR_LIT("_data"));
            const char *suggestion = is_data ? ".data" : ".rdata";
            Str message = str_format(
                arena,
                "section %.*s nao e um nome que o NASM conheca no %.*s (so .text, .data, .rdata, "
                ".bss, .pdata, .xdata): ela vira secao de CODIGO executavel com os dados dentro. "
                "Troque por section %s (o nome tambem monta no elf64) ou, para manter %.*s fora "
                "do Windows, use %%ifdef WIN32 / section %s / %%else / section %.*s / %%endif",
                STR_PRINT(name), STR_PRINT(format), suggestion, STR_PRINT(name), suggestion,
                STR_PRINT(name));
            Finding *finding = finding_new(arena, "SEC001", place, message, (Str){ 0 });
            finding->subject = name;
            finding_list_add(sections->findings, finding);
        }
    }
}

/* ------------------------------------------------------------------ SEC002 */

/* `text` with the first `from` replaced by `to`. */
static Str replace_first(Arena *arena, Str text, Str from, Str to) {
    size_t at;
    if (!str_find(text, from, &at)) {
        return text;
    }
    return str_format(arena, "%.*s%.*s%.*s", (int)at, text.data, STR_PRINT(to),
                      STR_PRINT(str_slice(text, at + from.length, text.length)));
}

static void check_data_in_text(Sections *sections) {
    const Program *program = sections->program;
    Arena *arena = sections->arena;
    Map by_site;                /* "line:file" -> Finding * */
    map_init(&by_site, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = table_of(sections, u);
        Str source = file_full_path(arena, nasm_unit_of(sections, u)->source);
        Str source_name = file_name_of(source);
        bool is_explicit = false;   /* a section directive the user wrote came before */
        Str last_run = { 0 };       /* the file of the current run of data in .text */
        bool in_run = false;
        for (size_t i = 0; i < table->statements.count; i++) {
            const NasmStatement *statement = vec_at(&table->statements, i);
            const NasmOperation *op = &statement->op;
            Str section = placed_section(table, i);
            if (is_section_directive(op) && !statement->line->is_expansion) {
                is_explicit = true;
                in_run = false;
                continue;
            }
            if (op->kind == NASM_OP_INSTRUCTION) {
                in_run = false;
                continue;
            }
            if ((op->kind != NASM_OP_DATA && op->kind != NASM_OP_RESERVE)
                || !str_equal(section, STR_LIT(".text"))) {
                continue;
            }
            Str file = file_full_path(arena, statement->line->site.file);
            bool is_source = file_same_path(file, source);
            if (is_explicit && is_source) {
                continue;   /* data written on purpose after section .text in the .asm itself */
            }
            if (in_run && file_same_path(last_run, file)) {
                continue;   /* the same block: one finding per run */
            }
            in_run = true;
            last_run = file;
            FindingLocation place = program_location(program, statement->line->site);
            Str key = str_format(arena, "%d:%.*s", place.line, STR_PRINT(place.file));
            Finding *existing = map_get(&by_site, key);
            if (existing != nullptr) {
                size_t at;
                if (!str_find(existing->message, source_name, &at)) {
                    existing->message = replace_first(
                        arena, existing->message, STR_LIT(" (unidades: "),
                        str_format(arena, " (unidades: %.*s, ", STR_PRINT(source_name)));
                }
                continue;
            }
            Str file_name = file_name_of(file);
            Str why;
            Str where;
            if (!is_source) {
                why = str_format(arena, is_explicit
                                            ? "%.*s nao declara secao e o %%include dele esta "
                                              "numa secao .text"
                                            : "%.*s nao declara secao e o %%include dele esta "
                                              "antes de qualquer section",
                                 STR_PRINT(file_name));
                where = str_format(arena, "no comeco de %.*s, antes dos dados",
                                   STR_PRINT(file_name));
            } else {
                why = STR_LIT("nenhuma diretiva section antes deste ponto "
                              "(o NASM comeca em .text)");
                where = STR_LIT("antes desta linha");
            }
            Str label = statement->label != nullptr
                            ? str_format(arena, " (%.*s)", STR_PRINT(statement->label->name))
                            : (Str){ 0 };
            Str message = str_format(
                arena,
                "dados%.*s caem na secao .text: %.*s; ficam executaveis e misturados ao codigo "
                "(unidades: %.*s). Escreva section .data (ou .rdata para constantes, .bss para "
                "res*) %.*s",
                STR_PRINT(label), STR_PRINT(why), STR_PRINT(source_name), STR_PRINT(where));
            Finding *finding = finding_new(arena, "SEC002", place, message, (Str){ 0 });
            finding->subject = file_name;
            map_put(&by_site, key, finding);
            finding_list_add(sections->findings, finding);
        }
    }
}

/* ------------------------------------------------------------------ BLD001 */

typedef struct {
    int64_t exit_code;          /* as Python saw it: Windows exception codes are positive */
    Str standard_error;
} Assembly;

static Assembly assemble(Arena *arena, const NasmUnit *unit, const Vec *arguments,
                         Str folder) {
    Str stem = file_name_of(unit->source);
    for (size_t dot = stem.length; dot-- > 1;) {
        if (stem.data[dot] == '.') {
            stem = str_slice(stem, 0, dot);
            break;
        }
    }
    Str object = file_join(arena, folder, str_format(arena, "%.*s.o", STR_PRINT(stem)));
    Vec command;
    vec_init(&command, arena, sizeof(Str));
    for (size_t a = 0; a < arguments->count; a++) {
        *(Str *)vec_push(&command) = *(Str *)vec_at(arguments, a);
    }
    NasmMaterialized source;
    Error error;
    if (!nasm_overlay_materialize(arena, unit->overlay, unit->source, &source, &error)) {
        return (Assembly){ TIMED_OUT, str_copy(arena, str_from_cstr(error.message)) };
    }
    for (size_t a = 0; a < source.extra_arguments.count; a++) {
        *(Str *)vec_push(&command) = *(Str *)vec_at(&source.extra_arguments, a);
    }
    *(Str *)vec_push(&command) = STR_LIT("-o");
    *(Str *)vec_push(&command) = object;
    *(Str *)vec_push(&command) = source.source;
    ProcessCommand run = {
        .program = unit->nasm,
        .arguments = command.items,
        .argument_count = command.count,
        .working_directory = unit->cwd,
        .timeout_ms = ASSEMBLY_TIMEOUT_MS,
    };
    ProcessOutput output;
    bool has_run = process_run(arena, &run, &output, &error);
    nasm_overlay_release(&source);
    if (!has_run) {
        return (Assembly){ TIMED_OUT, STR_LIT("tempo esgotado (120 s)") };
    }
    return (Assembly){ (int64_t)(uint32_t)output.exit_code,
                       nasm_overlay_restore_paths(arena, &source, output.standard_error) };
}

/* An abnormal exit: an exception code, not NASM's 1 for an error. */
static bool crashed(int64_t exit_code) {
    return exit_code < 0 || exit_code >= 0xC000'0000;
}

static Str exit_text(Arena *arena, int64_t exit_code) {
    if (exit_code < 0) {
        return str_format(arena, "sinal %lld", (long long)-exit_code);
    }
    if (exit_code >= 0xC000'0000) {
        const char *name = exit_code == 0xC000'0005   ? ", acesso invalido a memoria"
                           : exit_code == 0xC000'00FD ? ", estouro de pilha"
                                                      : "";
        return str_format(arena, "codigo 0x%08llX%s", (unsigned long long)exit_code, name);
    }
    return str_format(arena, "codigo %lld", (long long)exit_code);
}

/* The lines of `text`. */
static Vec split_lines(Arena *arena, Str text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    size_t start = 0;
    while (start < text.length) {
        size_t end = start;
        while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
            end += 1;
        }
        *(Str *)vec_push(&lines) = str_slice(text, start, end);
        start = end + 1;
        if (end < text.length && text.data[end] == '\r' && start < text.length
            && text.data[start] == '\n') {
            start += 1;
        }
    }
    return lines;
}

typedef struct {
    Str file;
    int line;
    Str message;
} NasmError;

/* FILE:LINE: error|fatal: MESSAGE, with the shortest FILE that fits. */
static bool read_error_line(Str line, NasmError *error) {
    for (size_t colon = 1; colon < line.length; colon++) {
        if (line.data[colon] != ':') {
            continue;
        }
        size_t at = colon + 1;
        int number = 0;
        size_t digits_start = at;
        while (at < line.length && line.data[at] >= '0' && line.data[at] <= '9') {
            number = number * 10 + (line.data[at] - '0');
            at += 1;
        }
        if (at == digits_start) {
            continue;
        }
        Str rest = str_slice(line, at, line.length);
        Str message;
        if (str_starts_with(rest, STR_LIT(": error: "))) {
            message = str_slice(rest, 9, rest.length);
        } else if (str_starts_with(rest, STR_LIT(": fatal: "))) {
            message = str_slice(rest, 9, rest.length);
        } else {
            continue;
        }
        *error = (NasmError){ str_slice(line, 0, colon), number, message };
        return true;
    }
    return false;
}

static int compare_str(const void *a, const void *b) {
    Str x = *(const Str *)a;
    Str y = *(const Str *)b;
    size_t length = x.length < y.length ? x.length : y.length;
    int by_bytes = memcmp(x.data, y.data, length);
    if (by_bytes != 0) {
        return by_bytes;
    }
    return x.length < y.length ? -1 : x.length > y.length;
}

/* The unit's executable sections with content, sorted by name, each with the directive
   that opened it (none for the implicit .text). */
typedef struct {
    Str name;
    bool has_site;
    NasmPosition site;
} ExecutableSection;

static Vec executable_sections(const Sections *sections, size_t unit) {
    Arena *arena = sections->arena;
    const NasmSymbolTable *table = table_of(sections, unit);
    bool is_coff = is_one_of(nasm_unit_of(sections, unit)->format, COFF_FORMATS);
    Map is_code;                /* name -> (void *)1 code, (void *)2 data: the first directive */
    map_init(&is_code, arena);
    Map opened;                 /* name -> NasmPosition * */
    map_init(&opened, arena);
    Vec content;                /* Str */
    vec_init(&content, arena, sizeof(Str));
    for (size_t i = 0; i < table->statements.count; i++) {
        const NasmStatement *statement = vec_at(&table->statements, i);
        Str placed = placed_section(table, i);
        if (is_section_directive(&statement->op)) {
            SectionDirective section = read_section(arena, &statement->op);
            bool is_executable = is_coff ? is_coff_code(&section)
                                         : str_starts_with(section.name, STR_LIT(".text"));
            if (map_get(&is_code, section.name) == nullptr) {
                map_put(&is_code, section.name, (void *)(uintptr_t)(is_executable ? 1 : 2));
            }
            if (!statement->line->is_expansion && map_get(&opened, section.name) == nullptr) {
                NasmPosition *site = arena_alloc(arena, sizeof(NasmPosition));
                *site = statement->line->site;
                map_put(&opened, section.name, site);
            }
        } else if (is_content(statement->op.kind) && takes_room(placed)) {
            add_name(&content, placed);
        }
    }
    if (map_get(&is_code, STR_LIT(".text")) == nullptr) {
        map_put(&is_code, STR_LIT(".text"), (void *)1);
    }
    qsort(content.items, content.count, sizeof(Str), compare_str);
    Vec out;
    vec_init(&out, arena, sizeof(ExecutableSection));
    for (size_t c = 0; c < content.count; c++) {
        Str name = *(Str *)vec_at(&content, c);
        if ((uintptr_t)map_get(&is_code, name) != 1) {
            continue;
        }
        const NasmPosition *site = map_get(&opened, name);
        ExecutableSection *section = vec_push(&out);
        *section = (ExecutableSection){ .name = name, .has_site = site != nullptr };
        if (site != nullptr) {
            section->site = *site;
        }
    }
    return out;
}

static bool has_location(const Vec *locations, FindingLocation location) {
    for (size_t l = 0; l < locations->count; l++) {
        const FindingLocation *other = vec_at(locations, l);
        if (str_equal(other->file, location.file) && other->line == location.line) {
            return true;
        }
    }
    return false;
}

/* What the build's debug output may trip on: several executable sections with lines from
   different files. Appends to `message` and `related`. */
static void explain_debug_crash(const Sections *sections, size_t unit, Str source,
                                StrBuilder *message, Vec *related) {
    const Program *program = sections->program;
    Arena *arena = sections->arena;
    const NasmSymbolTable *table = table_of(sections, unit);
    Vec executable = executable_sections(sections, unit);
    if (executable.count < 2) {
        return;
    }
    StrBuilder description;
    str_builder_init(&description, arena);
    for (size_t e = 0; e < executable.count; e++) {
        const ExecutableSection *section = vec_at(&executable, e);
        Vec files;              /* Str, sorted and unique */
        vec_init(&files, arena, sizeof(Str));
        for (size_t i = 0; i < table->statements.count; i++) {
            const NasmStatement *statement = vec_at(&table->statements, i);
            if (is_content(statement->op.kind)
                && str_equal(placed_section(table, i), section->name)) {
                add_name(&files, file_name_of(statement->line->position.file));
            }
        }
        qsort(files.items, files.count, sizeof(Str), compare_str);
        if (e > 0) {
            str_builder_append(&description, STR_LIT("; "));
        }
        str_builder_append_format(&description, "%.*s: ", STR_PRINT(section->name));
        for (size_t f = 0; f < files.count; f++) {
            if (f > 0) {
                str_builder_append(&description, STR_LIT(", "));
            }
            str_builder_append(&description, *(Str *)vec_at(&files, f));
        }
    }
    str_builder_append_format(
        message,
        ". A unidade tem %zu secoes executaveis com linhas de arquivos diferentes (%.*s), "
        "combinacao que derruba o NASM 3 com -F cv8: deixe so a .text executavel (SEC001) ou "
        "tire dela os dados vindos de include (SEC002); qualquer um dos dois costuma bastar",
        executable.count, STR_PRINT(str_builder_result(&description)));
    for (size_t e = 0; e < executable.count; e++) {
        const ExecutableSection *section = vec_at(&executable, e);
        if (section->has_site) {
            *(FindingLocation *)vec_push(related) = program_location(program, section->site);
        }
    }
    for (size_t i = 0; i < table->statements.count; i++) {
        const NasmStatement *statement = vec_at(&table->statements, i);
        NasmOpKind kind = statement->op.kind;
        if (kind != NASM_OP_DATA && kind != NASM_OP_RESERVE) {
            continue;
        }
        bool is_executable = false;
        for (size_t e = 0; e < executable.count && !is_executable; e++) {
            is_executable = str_equal(((ExecutableSection *)vec_at(&executable, e))->name,
                                      placed_section(table, i));
        }
        if (is_executable
            && !file_same_path(file_full_path(arena, statement->line->site.file), source)) {
            FindingLocation place = program_location(program, statement->line->site);
            if (!has_location(related, place)) {
                *(FindingLocation *)vec_push(related) = place;
            }
            break;
        }
    }
}

static void check_build(Sections *sections) {
    const Program *program = sections->program;
    Arena *arena = sections->arena;
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmUnit *unit = nasm_unit_of(sections, u);
        Vec arguments = nasm_unit_arguments(arena, unit);
        for (size_t f = 0; f < unit->build_flags.count; f++) {
            *(Str *)vec_push(&arguments) = *(Str *)vec_at(&unit->build_flags, f);
        }
        Str folder;
        Error error;
        if (!file_make_temp_folder(arena, &folder, &error)) {
            continue;
        }
        Assembly built = assemble(arena, unit, &arguments, folder);
        if (built.exit_code == 0) {
            file_remove_temp_folder(folder);
            continue;
        }
        Vec plain;              /* the arguments without the debug flags */
        vec_init(&plain, arena, sizeof(Str));
        StrBuilder shown;
        str_builder_init(&shown, arena);
        for (size_t a = 0; a < arguments.count; a++) {
            Str argument = *(Str *)vec_at(&arguments, a);
            bool is_debug = str_equal(argument, STR_LIT("-g"))
                            || str_starts_with(argument, STR_LIT("-F"));
            if (!is_debug) {
                *(Str *)vec_push(&plain) = argument;
            }
            if (is_debug || str_starts_with(argument, STR_LIT("-O"))) {
                if (str_builder_result(&shown).length > 0) {
                    str_builder_append_char(&shown, ' ');
                }
                str_builder_append(&shown, argument);
            }
        }
        bool has_debug = plain.count != arguments.count;
        int64_t plain_exit = has_debug ? assemble(arena, unit, &plain, folder).exit_code
                                       : built.exit_code;
        file_remove_temp_folder(folder);

        Str source = file_full_path(arena, unit->source);
        Str source_name = file_name_of(source);
        Str flags = str_builder_result(&shown);
        if (flags.length == 0) {
            flags = str_format(arena, "-f %.*s", STR_PRINT(unit->format));
        }
        Vec lines = split_lines(arena, built.standard_error);
        NasmError nasm_error;
        bool has_error = false;
        for (size_t l = 0; l < lines.count && !has_error; l++) {
            has_error = read_error_line(*(Str *)vec_at(&lines, l), &nasm_error);
        }
        Finding *finding;
        if (has_error && !crashed(built.exit_code)) {
            Str file = file_is_absolute(nasm_error.file)
                           ? nasm_error.file
                           : file_join(arena, unit->cwd, nasm_error.file);
            NasmPosition site = { file_full_path(arena, file), nasm_error.line };
            Str message = str_format(arena, "o NASM nao monta %.*s (com %.*s): %.*s; o nasm -E da "
                                            "analise so pre-processa, entao este erro so aparece "
                                            "na compilacao",
                                     STR_PRINT(source_name), STR_PRINT(flags),
                                     STR_PRINT(str_trim(nasm_error.message)));
            finding = finding_new(arena, "BLD001", program_location(program, site), message,
                                  (Str){ 0 });
        } else {
            StrBuilder message;
            str_builder_init(&message, arena);
            str_builder_append_format(&message, "o NASM terminou com falha interna (%.*s) sem "
                                                "mensagem ao montar %.*s com %.*s, como o build "
                                                "faz",
                                      STR_PRINT(exit_text(arena, built.exit_code)),
                                      STR_PRINT(source_name), STR_PRINT(flags));
            Vec related;
            vec_init(&related, arena, sizeof(FindingLocation));
            Str complaint = str_trim(built.standard_error);
            if (plain_exit == 0 && has_debug) {
                str_builder_append(&message, STR_LIT("; sem as flags de debug a unidade monta, "
                                                     "entao a falha esta na geracao de debug"));
                explain_debug_crash(sections, u, source, &message, &related);
            } else if (complaint.length > 0) {
                Vec complaint_lines = split_lines(arena, complaint);
                str_builder_append_format(&message, ": %.*s",
                                          STR_PRINT(*(Str *)vec_at(&complaint_lines,
                                                                   complaint_lines.count - 1)));
            }
            finding = finding_new(arena, "BLD001",
                                  program_location(program, (NasmPosition){ source, 1 }),
                                  str_builder_result(&message), (Str){ 0 });
            finding->related = related;
        }
        finding->subject = source_name;
        /* One per unit, even when two units fail at the same place. */
        *(Finding **)vec_push(&sections->findings->items) = finding;
    }
}

FindingList sections_check(const Program *program) {
    FindingList findings;
    finding_list_init(&findings, program->arena);
    Sections sections = { program, program->arena, &findings };
    check_unknown_coff(&sections);
    check_data_in_text(&sections);
    check_build(&sections);
    return findings;
}
