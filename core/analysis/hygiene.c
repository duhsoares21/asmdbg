/*
 * analysis/hygiene.c — the hygiene rules, over the symbol tables and the directive scans.
 *
 * Several rules look for a name in the project's C text as a whole word (str_is_word_char).
 */
#include "analysis/hygiene.h"

#include <stdlib.h>
#include <string.h>

#include "analysis/access.h"
#include "analysis/includes.h"
#include "base/file.h"
#include "base/glob.h"
#include "nasm/keywords.h"
#include "nasm/registers.h"

typedef struct {
    const Program *program;
    const Prototypes *prototypes;
    Arena *arena;
    FindingList *findings;
} Hygiene;

static void add(Hygiene *hygiene, const char *rule, NasmPosition site, Str message,
                Str subject) {
    Finding *finding = finding_new(hygiene->arena, rule,
                                   program_location(hygiene->program, site), message,
                                   (Str){ 0 });
    finding->subject = subject;
    finding_list_add(hygiene->findings, finding);
}

static const NasmSymbolTable *table_of(const Hygiene *hygiene, size_t unit) {
    return program_unit(hygiene->program, unit)->table;
}

static Str source_of(const Hygiene *hygiene, size_t unit) {
    return table_of(hygiene, unit)->preprocessed->unit->source;
}

/* \bNAME\b somewhere in `text`. */
static bool has_word(Str text, Str name) {
    if (name.length == 0) {
        return false;
    }
    for (size_t at = 0; at + name.length <= text.length; at++) {
        if (memcmp(text.data + at, name.data, name.length) == 0 && str_is_word_boundary(text, at)
            && str_is_word_boundary(text, at + name.length)) {
            return true;
        }
    }
    return false;
}

/* How many times \bNAME\s*\( appears in `text`: calls, and the definition. */
static size_t count_calls(Str text, Str name) {
    size_t count = 0;
    for (size_t at = 0; at + name.length <= text.length; at++) {
        if (memcmp(text.data + at, name.data, name.length) != 0
            || !str_is_word_boundary(text, at)) {
            continue;
        }
        size_t next = at + name.length;
        while (next < text.length && str_is_space(text.data[next])) {
            next += 1;
        }
        if (next < text.length && text.data[next] == '(') {
            count += 1;
        }
    }
    return count;
}

static Str key_of_site(Arena *arena, NasmPosition site) {
    return str_format(arena, "%d:%.*s", site.line, STR_PRINT(site.file));
}

static bool is_struc_name(const NasmSymbolTable *table, Str name) {
    if (map_get(&table->strucs, name) != nullptr) {
        return true;
    }
    for (size_t dot = name.length; dot-- > 0;) {
        if (name.data[dot] == '.') {
            return map_get(&table->strucs, str_slice(name, 0, dot)) != nullptr;
        }
    }
    return false;
}

static bool in_real_section(const NasmSymbol *symbol) {
    return symbol->section.length > 0 && !str_equal(symbol->section, NASM_ABSOLUTE_SECTION);
}

static bool is_code_section(const NasmSymbolTable *table, Str name) {
    const NasmSection *section = map_get(&table->sections, name);
    return section != nullptr && section->has_code;
}

/* The C sources that exist, read, with their paths (parallel arrays). */
typedef struct {
    Vec paths;                  /* Str */
    Vec texts;                  /* Str */
    Str joined;                 /* every text, joined by '\n' */
} CTexts;

static CTexts read_c_sources(const Hygiene *hygiene) {
    Arena *arena = hygiene->arena;
    CTexts texts;
    vec_init(&texts.paths, arena, sizeof(Str));
    vec_init(&texts.texts, arena, sizeof(Str));
    StrBuilder joined;
    str_builder_init(&joined, arena);
    const Vec *sources = &hygiene->program->project->c_sources;
    for (size_t s = 0; s < sources->count; s++) {
        Str path = *(Str *)vec_at(sources, s);
        Str text;
        Error error;
        if (!file_exists(path) || !file_read_all(arena, path, &text, &error)) {
            continue;
        }
        if (texts.texts.count > 0) {
            str_builder_append_char(&joined, '\n');
        }
        str_builder_append(&joined, text);
        *(Str *)vec_push(&texts.paths) = path;
        *(Str *)vec_push(&texts.texts) = text;
    }
    texts.joined = str_builder_result(&joined);
    return texts;
}

/* ------------------------------------------------------------------ the names a line uses */

static void put_all(Map *set, const Vec *names) {
    for (size_t n = 0; n < names->count; n++) {
        map_put(set, *(Str *)vec_at(names, n), (void *)1);
    }
}

static void put_expr(Arena *arena, Map *set, const NasmExpr *expr) {
    if (expr != nullptr && expr->root != nullptr) {
        Vec names = nasm_node_symbols(arena, expr->root);
        put_all(set, &names);
    }
}

static void put_operand(Arena *arena, Map *set, const NasmOperand *operand) {
    if (operand->kind == NASM_OPERAND_IMMEDIATE) {
        put_expr(arena, set, &operand->expr);
    } else if (operand->kind == NASM_OPERAND_MEMORY) {
        put_expr(arena, set, operand->memory.displacement);
    }
}

/* Every symbol the expressions of a statement name. */
static void put_symbols(Arena *arena, Map *set, const NasmOperation *op) {
    switch (op->kind) {
    case NASM_OP_INSTRUCTION:
        for (size_t k = 0; k < op->operand_count; k++) {
            put_operand(arena, set, &op->operands[k]);
        }
        put_expr(arena, set, op->times);
        break;
    case NASM_OP_DATA:
        for (size_t i = 0; i < op->item_count; i++) {
            if (op->items[i].kind == NASM_ITEM_EXPR) {
                put_expr(arena, set, &op->items[i].expr);
            }
        }
        put_expr(arena, set, op->times);
        break;
    case NASM_OP_RESERVE:
        put_expr(arena, set, &op->count);
        break;
    case NASM_OP_EQU:
        put_expr(arena, set, &op->value);
        break;
    default:
        break;
    }
}

static void put_unit_symbols(const Hygiene *hygiene, size_t unit, Map *set) {
    const Vec *statements = &table_of(hygiene, unit)->statements;
    for (size_t i = 0; i < statements->count; i++) {
        put_symbols(hygiene->arena, set, &((NasmStatement *)vec_at(statements, i))->op);
    }
}

/* ------------------------------------------------------------------ HYG001, HYG003-005 */

static bool is_resolved(const Hygiene *hygiene, Str name) {
    const Program *program = hygiene->program;
    if (map_get(&program->global_definitions, name) != nullptr
        || map_get(&hygiene->prototypes->functions, name) != nullptr
        || map_get(&hygiene->prototypes->variables, name) != nullptr) {
        return true;
    }
    const Vec *known = &program->project->known_externs;
    for (size_t k = 0; k < known->count; k++) {
        if (glob_match(*(Str *)vec_at(known, k), name, false)) {
            return true;
        }
    }
    return false;
}

typedef struct {
    Str file;                   /* the file name alone */
    FindingLocation location;
} LocalDefinition;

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

/* The definitions of `name` as a label without global, one per place. */
static Vec local_definitions(const Hygiene *hygiene, Str name) {
    const Program *program = hygiene->program;
    Vec out;                    /* LocalDefinition */
    vec_init(&out, hygiene->arena, sizeof(LocalDefinition));
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = table_of(hygiene, u);
        const NasmSymbol *symbol = map_get(&table->symbols, name);
        if (symbol == nullptr || symbol->kind != NASM_SYMBOL_LABEL || symbol->is_local
            || symbol->is_special || !in_real_section(symbol)
            || map_get(&table->globals, name) != nullptr
            || map_get(&table->externs, name) != nullptr) {
            continue;
        }
        FindingLocation location = program_location(program, symbol->site);
        bool is_known = false;
        for (size_t d = 0; d < out.count && !is_known; d++) {
            const LocalDefinition *other = vec_at(&out, d);
            is_known = str_equal(other->location.file, location.file)
                       && other->location.line == location.line;
        }
        if (!is_known) {
            *(LocalDefinition *)vec_push(&out) = (LocalDefinition){
                file_name_of(symbol->site.file), location,
            };
        }
    }
    return out;
}

typedef struct {
    NasmPosition site;
    Str name;
    bool is_used;
} ExternSite;

static void report_unresolved(Hygiene *hygiene, const ExternSite *extern_site) {
    Arena *arena = hygiene->arena;
    Str name = extern_site->name;
    Vec local = local_definitions(hygiene, name);
    Str hint = { 0 };
    if (local.count > 0) {
        Vec files;              /* Str, sorted and unique */
        vec_init(&files, arena, sizeof(Str));
        for (size_t d = 0; d < local.count; d++) {
            *(Str *)vec_push(&files) = ((LocalDefinition *)vec_at(&local, d))->file;
        }
        qsort(files.items, files.count, sizeof(Str), compare_str);
        StrBuilder list;
        str_builder_init(&list, arena);
        for (size_t f = 0; f < files.count; f++) {
            Str file = *(Str *)vec_at(&files, f);
            if (f > 0 && str_equal(file, *(Str *)vec_at(&files, f - 1))) {
                continue;
            }
            if (f > 0) {
                str_builder_append(&list, STR_LIT(", "));
            }
            str_builder_append(&list, file);
        }
        hint = str_format(arena, "; existe %.*s sem global em %.*s: falta global %.*s la",
                          STR_PRINT(name), STR_PRINT(str_builder_result(&list)), STR_PRINT(name));
    }
    Str message = str_format(arena, "extern %.*s nao e definido em nenhum .asm (global), nos "
                                    "fontes/headers C nem em known_externs%.*s",
                             STR_PRINT(name), STR_PRINT(hint));
    Finding *finding = finding_new(arena, "HYG001",
                                   program_location(hygiene->program, extern_site->site),
                                   message, (Str){ 0 });
    finding->subject = name;
    for (size_t d = 0; d < local.count; d++) {
        *(FindingLocation *)vec_push(&finding->related)
            = ((LocalDefinition *)vec_at(&local, d))->location;
    }
    finding_list_add(hygiene->findings, finding);
}

static void check_declarations(Hygiene *hygiene) {
    const Program *program = hygiene->program;
    Arena *arena = hygiene->arena;
    Vec externs;                /* ExternSite, one per place */
    vec_init(&externs, arena, sizeof(ExternSite));
    Map extern_index;           /* "line:file" -> size_t * into externs */
    map_init(&extern_index, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = table_of(hygiene, u);
        for (size_t i = 0; i < table->statements.count; i++) {
            const NasmStatement *statement = vec_at(&table->statements, i);
            const NasmLabel *label = statement->label;
            if (label != nullptr && !label->has_colon && statement->op.kind == NASM_OP_NONE) {
                add(hygiene, "HYG005", statement->line->site,
                    str_format(arena, "label %.*s sem ':'; o NASM aceita a forma, mas use "
                                      "dois-pontos para deixar a definicao explicita",
                               STR_PRINT(label->name)),
                    label->name);
            }
        }
        for (size_t g = 0; g < table->globals.entries.count; g++) {
            const MapEntry *entry = vec_at(&table->globals.entries, g);
            const NasmSymbol *symbol = map_get(&table->symbols, entry->key);
            if (symbol == nullptr || symbol->kind == NASM_SYMBOL_EXTERN) {
                add(hygiene, "HYG004", *(NasmPosition *)entry->value,
                    str_format(arena, "global %.*s declarado sem label ou definicao "
                                      "correspondente",
                               STR_PRINT(entry->key)),
                    entry->key);
            }
        }
        Map references;
        map_init(&references, arena);
        put_unit_symbols(hygiene, u, &references);
        for (size_t e = 0; e < table->externs.entries.count; e++) {
            const MapEntry *entry = vec_at(&table->externs.entries, e);
            NasmPosition site = *(NasmPosition *)entry->value;
            Str key = key_of_site(arena, site);
            size_t *index = map_get(&extern_index, key);
            if (index == nullptr) {
                index = arena_alloc(arena, sizeof(size_t));
                *index = externs.count;
                map_put(&extern_index, key, index);
                *(ExternSite *)vec_push(&externs) = (ExternSite){ site, entry->key, false };
            }
            ExternSite *extern_site = vec_at(&externs, *index);
            extern_site->name = entry->key;
            extern_site->is_used |= map_get(&references, entry->key) != nullptr;
        }
    }
    for (size_t e = 0; e < externs.count; e++) {
        const ExternSite *extern_site = vec_at(&externs, e);
        if (!is_resolved(hygiene, extern_site->name)) {
            report_unresolved(hygiene, extern_site);
        }
        if (!extern_site->is_used) {
            add(hygiene, "HYG003", extern_site->site,
                str_format(arena, "extern %.*s declarado e nunca usado",
                           STR_PRINT(extern_site->name)),
                extern_site->name);
        }
    }
}

/* ------------------------------------------------------------------ HYG002 */

/* [A-Za-z_.?@$][\w.?$@#~]* */
static bool is_identifier(Str text) {
    if (text.length == 0) {
        return false;
    }
    char first = text.data[0];
    bool starts = (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z')
                  || strchr("_.?@$", first) != nullptr;
    if (!starts) {
        return false;
    }
    for (size_t i = 1; i < text.length; i++) {
        char c = text.data[i];
        if (!str_is_word_char(c) && strchr(".?$@#~", c) == nullptr) {
            return false;
        }
    }
    return true;
}

/* The first word of `text` and the rest, trimmed (Python's split(None, 1)). */
static bool split_first(Str text, Str *first, Str *rest) {
    size_t at = 0;
    while (at < text.length && str_is_space(text.data[at])) {
        at += 1;
    }
    size_t end = at;
    while (end < text.length && !str_is_space(text.data[end])) {
        end += 1;
    }
    if (end == at) {
        return false;
    }
    *first = str_slice(text, at, end);
    *rest = str_trim(str_slice(text, end, text.length));
    return true;
}

static bool is_define(Str name) {
    static const char *const DEFINES[] = { "define", "xdefine", "idefine", "xidefine" };
    for (size_t i = 0; i < 4; i++) {
        if (str_equal(name, str_from_cstr(DEFINES[i]))) {
            return true;
        }
    }
    return false;
}

/* A word NASM gives a meaning of its own, so a %define to it is not a symbol. */
static bool is_reserved_word(const NasmKeywords *keywords, Str low) {
    static const char *const OPERATOR_WORDS[] = {
        "rel", "abs", "strict", "short", "near", "far", "nosplit", "seg", "wrt", "times", "equ",
        nullptr,
    };
    NasmRegister reg;
    for (const char *const *word = OPERATOR_WORDS; *word != nullptr; word++) {
        if (str_equal(low, str_from_cstr(*word))) {
            return true;
        }
    }
    return nasm_register_find(low, &reg) || nasm_is_mnemonic(keywords, low)
           || nasm_data_size(low) != 0 || nasm_reserve_size(low) != 0
           || nasm_size_keyword(low) != 0 || nasm_is_directive_word(low);
}

static void check_defines(Hygiene *hygiene) {
    const Program *program = hygiene->program;
    Arena *arena = hygiene->arena;
    NasmKeywords keywords;
    nasm_keywords_init(&keywords, arena);
    Map reported;               /* "line:file" of %defines already reported */
    map_init(&reported, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = table_of(hygiene, u);
        const NasmDirectiveScan *scan = &table->preprocessed->scan;
        Map macros;             /* lower-case names */
        map_init(&macros, arena);
        for (size_t m = 0; m < scan->macros.count; m++) {
            Str name = ((NasmMacro *)vec_at(&scan->macros, m))->name;
            map_put(&macros, str_lower(arena, name), (void *)1);
        }
        Map define_names;       /* the names of every %define, active or not */
        map_init(&define_names, arena);
        for (size_t d = 0; d < scan->directives.count; d++) {
            const NasmDirective *directive = vec_at(&scan->directives, d);
            Str first;
            Str rest;
            if (str_ends_with(directive->name, STR_LIT("define"))
                && split_first(directive->args, &first, &rest)) {
                map_put(&define_names, first, (void *)1);
            }
        }
        for (size_t d = 0; d < scan->directives.count; d++) {
            const NasmDirective *directive = vec_at(&scan->directives, d);
            Str name;
            Str value;
            if (directive->is_active != NASM_YES || !is_define(directive->name)
                || !split_first(directive->args, &name, &value) || value.length == 0
                || memchr(name.data, '(', name.length) != nullptr) {
                continue;
            }
            Str key = key_of_site(arena, directive->position);
            if (map_get(&reported, key) != nullptr || !is_identifier(value)) {
                continue;
            }
            Str low = str_lower(arena, value);
            if (is_reserved_word(&keywords, low) || map_get(&macros, low) != nullptr
                || map_get(&define_names, value) != nullptr) {
                continue;
            }
            const NasmSymbol *symbol = map_get(&table->symbols, value);
            bool is_declared = map_get(&table->externs, value) != nullptr
                               || map_get(&table->globals, value) != nullptr
                               || (symbol != nullptr && symbol->kind != NASM_SYMBOL_EXTERN);
            if (is_declared) {
                continue;
            }
            map_put(&reported, key, (void *)1);
            add(hygiene, "HYG002", directive->position,
                str_format(arena, "%%define %.*s aponta para %.*s, que nao e extern, global nem "
                                  "label",
                           STR_PRINT(name), STR_PRINT(value)),
                name);
        }
    }
}

/* ------------------------------------------------------------------ HYG006, HYG007 */

typedef struct {
    Str name;
    NasmPosition site;
    bool is_read;
    bool is_written;
} DataUse;

static bool is_exchange(Str m) {
    return str_equal(m, STR_LIT("xchg")) || str_equal(m, STR_LIT("xadd"))
           || str_equal(m, STR_LIT("cmpxchg"));
}

/* The names a unit reads and writes. inc/add [x] count as writes only: they read just to
   write back. Taking an address counts as a read. */
static void find_uses(const Hygiene *hygiene, size_t unit, Map *reads, Map *writes) {
    Arena *arena = hygiene->arena;
    const Vec *statements = &table_of(hygiene, unit)->statements;
    for (size_t i = 0; i < statements->count; i++) {
        const NasmOperation *op = &((NasmStatement *)vec_at(statements, i))->op;
        if (op->kind != NASM_OP_INSTRUCTION) {
            put_symbols(arena, reads, op);
            continue;
        }
        for (size_t k = 0; k < op->operand_count; k++) {
            const NasmOperand *operand = &op->operands[k];
            if (operand->kind == NASM_OPERAND_MEMORY) {
                bool is_write = access_writes_memory(op, k) && !is_exchange(op->word);
                put_expr(arena, is_write ? writes : reads, operand->memory.displacement);
            } else if (operand->kind == NASM_OPERAND_IMMEDIATE) {
                put_expr(arena, reads, &operand->expr);
            }
        }
        put_expr(arena, reads, op->times);
    }
}

static void check_unused_data(Hygiene *hygiene, const CTexts *c_texts) {
    const Program *program = hygiene->program;
    Arena *arena = hygiene->arena;
    Map extern_names;
    map_init(&extern_names, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const Map *externs = &table_of(hygiene, u)->externs;
        for (size_t e = 0; e < externs->entries.count; e++) {
            map_put(&extern_names, ((MapEntry *)vec_at(&externs->entries, e))->key, (void *)1);
        }
    }
    Vec uses;                   /* DataUse, one per place of definition */
    vec_init(&uses, arena, sizeof(DataUse));
    Map use_index;              /* "line:file" -> size_t * into uses */
    map_init(&use_index, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = table_of(hygiene, u);
        Map reads;
        Map writes;
        map_init(&reads, arena);
        map_init(&writes, arena);
        find_uses(hygiene, u, &reads, &writes);
        for (size_t s = 0; s < table->symbols.entries.count; s++) {
            const MapEntry *entry = vec_at(&table->symbols.entries, s);
            const NasmSymbol *symbol = entry->value;
            Str name = entry->key;
            if (symbol->kind != NASM_SYMBOL_LABEL || symbol->is_special
                || !in_real_section(symbol) || is_code_section(table, symbol->section)
                || is_struc_name(table, name)) {
                continue;
            }
            bool is_read = map_get(&reads, name) != nullptr;
            bool is_written = map_get(&writes, name) != nullptr;
            /* Used by another unit or by the C (the other unit answers for itself). */
            if (map_get(&table->globals, name) != nullptr
                && (map_get(&extern_names, name) != nullptr
                    || has_word(c_texts->joined, name))) {
                is_read = true;
            }
            Str key = key_of_site(arena, symbol->site);
            size_t *index = map_get(&use_index, key);
            if (index == nullptr) {
                index = arena_alloc(arena, sizeof(size_t));
                *index = uses.count;
                map_put(&use_index, key, index);
                *(DataUse *)vec_push(&uses) = (DataUse){ name, symbol->site, false, false };
            }
            DataUse *use = vec_at(&uses, *index);
            use->is_read |= is_read;
            use->is_written |= is_written;
        }
    }
    for (size_t d = 0; d < uses.count; d++) {
        const DataUse *use = vec_at(&uses, d);
        if (use->is_read) {
            continue;
        }
        if (use->is_written) {
            add(hygiene, "HYG007", use->site,
                str_format(arena, "%.*s e escrito mas nunca lido: o valor guardado nao tem efeito",
                           STR_PRINT(use->name)),
                use->name);
        } else {
            add(hygiene, "HYG006", use->site,
                str_format(arena, "%.*s e definido e nunca referenciado", STR_PRINT(use->name)),
                use->name);
        }
    }
}

/* ------------------------------------------------------------------ HYG008 */

/* Line `number` (from 1) of `text`, or empty. */
static Str line_of(Str text, int number) {
    size_t start = 0;
    for (int line = 1; start <= text.length; line++) {
        size_t end = start;
        while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
            end += 1;
        }
        if (line == number) {
            return str_slice(text, start, end);
        }
        if (end == text.length) {
            break;
        }
        start = end + 1;
        if (text.data[end] == '\r' && start < text.length && text.data[start] == '\n') {
            start += 1;
        }
    }
    return (Str){ 0 };
}

/* \s*static\b */
static bool starts_static(Str line) {
    size_t at = 0;
    while (at < line.length && str_is_space(line.data[at])) {
        at += 1;
    }
    Str rest = str_slice(line, at, line.length);
    return str_starts_with(rest, STR_LIT("static")) && str_is_word_boundary(rest, 6);
}

static void check_unused_wrappers(Hygiene *hygiene, const CTexts *c_texts) {
    const Program *program = hygiene->program;
    Arena *arena = hygiene->arena;
    Map references;
    map_init(&references, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        put_unit_symbols(hygiene, u, &references);
    }
    const Vec *entries = &hygiene->prototypes->functions.entries;
    Vec names;                  /* Str, sorted */
    vec_init(&names, arena, sizeof(Str));
    for (size_t f = 0; f < entries->count; f++) {
        *(Str *)vec_push(&names) = ((MapEntry *)vec_at(entries, f))->key;
    }
    qsort(names.items, names.count, sizeof(Str), compare_str);
    for (size_t n = 0; n < names.count; n++) {
        Str name = *(Str *)vec_at(&names, n);
        const CFunction *function = map_get(&hygiene->prototypes->functions, name);
        Str text = { 0 };
        bool is_project_c = false;
        for (size_t t = 0; t < c_texts->paths.count && !is_project_c; t++) {
            if (str_equal(*(Str *)vec_at(&c_texts->paths, t), function->file)) {
                text = *(Str *)vec_at(&c_texts->texts, t);
                is_project_c = true;
            }
        }
        if (!function->is_defined || !is_project_c || map_get(&references, name) != nullptr
            || str_equal(name, STR_LIT("main"))) {
            continue;
        }
        if (starts_static(line_of(text, function->line))) {
            continue;
        }
        size_t calls = 0;
        for (size_t t = 0; t < c_texts->texts.count; t++) {
            calls += count_calls(*(Str *)vec_at(&c_texts->texts, t), name);
        }
        if (calls > 1) {
            continue;   /* the definition counts once; the rest are calls from C */
        }
        Str relative = file_relative_path(arena, function->file, program->project->root);
        char *file = arena_alloc(arena, relative.length + 1);
        for (size_t i = 0; i < relative.length; i++) {
            file[i] = relative.data[i] == '\\' ? '/' : relative.data[i];
        }
        Str message = str_format(arena, "%.*s e definida em %.*s e nunca chamada pelo asm nem "
                                        "pelo C do projeto",
                                 STR_PRINT(name), STR_PRINT(file_name_of(function->file)));
        Finding *finding = finding_new(arena, "HYG008",
                                       (FindingLocation){ { file, relative.length },
                                                          function->line },
                                       message, (Str){ 0 });
        finding->subject = name;
        finding_list_add(hygiene->findings, finding);
    }
}

/* ------------------------------------------------------------------ HYG009 */

typedef struct {
    size_t unit;
    NasmPosition site;
} UnitSite;

/* A label without global named like another unit's global: this file's references go to
   the local copy, while whoever declares extern uses the other one. */
static void check_shadowed_globals(Hygiene *hygiene) {
    const Program *program = hygiene->program;
    Arena *arena = hygiene->arena;
    Map extern_sites;           /* name -> Vec * of UnitSite */
    map_init(&extern_sites, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const Map *externs = &table_of(hygiene, u)->externs;
        for (size_t e = 0; e < externs->entries.count; e++) {
            const MapEntry *entry = vec_at(&externs->entries, e);
            Vec *sites = map_get(&extern_sites, entry->key);
            if (sites == nullptr) {
                sites = arena_alloc(arena, sizeof(Vec));
                vec_init(sites, arena, sizeof(UnitSite));
                map_put(&extern_sites, entry->key, sites);
            }
            *(UnitSite *)vec_push(sites) = (UnitSite){ u, *(NasmPosition *)entry->value };
        }
    }
    Map reported;               /* "line:file" */
    map_init(&reported, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmSymbolTable *table = table_of(hygiene, u);
        for (size_t s = 0; s < table->symbols.entries.count; s++) {
            const MapEntry *entry = vec_at(&table->symbols.entries, s);
            const NasmSymbol *symbol = entry->value;
            Str name = entry->key;
            const size_t *owner = map_get(&program->global_definitions, name);
            if (owner == nullptr || *owner == u || symbol->kind != NASM_SYMBOL_LABEL
                || symbol->is_local || symbol->is_special || !in_real_section(symbol)
                || map_get(&table->globals, name) != nullptr
                || map_get(&table->externs, name) != nullptr || is_struc_name(table, name)) {
                continue;
            }
            Str key = key_of_site(arena, symbol->site);
            if (map_get(&reported, key) != nullptr) {
                continue;
            }
            map_put(&reported, key, (void *)1);
            const NasmSymbol *exported = map_get(&table_of(hygiene, *owner)->symbols, name);
            Str exporter = file_name_of(source_of(hygiene, *owner));
            Str here = file_name_of(symbol->site.file);
            const Vec *sites = map_get(&extern_sites, name);
            Vec users;          /* Str, sorted and unique */
            vec_init(&users, arena, sizeof(Str));
            for (size_t k = 0; sites != nullptr && k < sites->count; k++) {
                const UnitSite *site = vec_at(sites, k);
                if (site->unit != u) {
                    *(Str *)vec_push(&users) = file_name_of(source_of(hygiene, site->unit));
                }
            }
            qsort(users.items, users.count, sizeof(Str), compare_str);
            StrBuilder list;
            str_builder_init(&list, arena);
            size_t user_count = 0;
            for (size_t k = 0; k < users.count; k++) {
                Str user = *(Str *)vec_at(&users, k);
                if (k > 0 && str_equal(user, *(Str *)vec_at(&users, k - 1))) {
                    continue;
                }
                if (user_count > 0) {
                    str_builder_append(&list, STR_LIT(", "));
                }
                str_builder_append(&list, user);
                user_count += 1;
            }
            Str via = { 0 };
            if (user_count > 0) {
                via = str_format(arena, "; %.*s (extern %.*s) %s o de %.*s, entao o que %.*s "
                                        "grava ou chama aqui nao chega %s",
                                 STR_PRINT(str_builder_result(&list)), STR_PRINT(name),
                                 user_count > 1 ? "usam" : "usa", STR_PRINT(exporter),
                                 STR_PRINT(here), user_count > 1 ? "neles" : "nele");
            }
            const char *what = is_code_section(table, symbol->section) ? "codigo" : "dado";
            Str message = str_format(
                arena,
                "%.*s (%s) e definido em %.*s sem global, mas %.*s exporta outro %.*s (global): "
                "as referencias de %.*s usam esta copia local%.*s. Se e a mesma "
                "variavel/funcao, apague esta definicao e declare extern %.*s; se e outra, "
                "renomeie",
                STR_PRINT(name), what, STR_PRINT(here), STR_PRINT(exporter), STR_PRINT(name),
                STR_PRINT(here), STR_PRINT(via), STR_PRINT(name));
            Finding *finding = finding_new(arena, "HYG009",
                                           program_location(program, symbol->site), message,
                                           (Str){ 0 });
            *(FindingLocation *)vec_push(&finding->related) = program_location(program,
                                                                              exported->site);
            for (size_t k = 0; sites != nullptr && k < sites->count; k++) {
                const UnitSite *site = vec_at(sites, k);
                if (site->unit != u) {
                    *(FindingLocation *)vec_push(&finding->related) = program_location(
                        program, site->site);
                }
            }
            finding->subject = name;
            finding_list_add(hygiene->findings, finding);
        }
    }
}

FindingList hygiene_check(const Program *program, const Prototypes *prototypes) {
    FindingList findings;
    finding_list_init(&findings, program->arena);
    Hygiene hygiene = { program, prototypes, program->arena, &findings };
    CTexts c_texts = read_c_sources(&hygiene);
    check_declarations(&hygiene);
    check_defines(&hygiene);
    check_unused_data(&hygiene, &c_texts);
    check_unused_wrappers(&hygiene, &c_texts);
    includes_check(program, &findings);
    check_shadowed_globals(&hygiene);
    return findings;
}
