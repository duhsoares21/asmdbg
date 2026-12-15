/*
 * nasm/symbols.c — building the symbol table of a unit. See symbols.h.
 *
 * The builder keeps what the assembler keeps while it walks the statements: the current
 * section, an offset per section (or "unknown" once code appears), the offset inside an
 * [absolute] block, the labels still waiting for the first data item that gives them an
 * element size, and the `equ`s that referred to symbols defined later.
 */
#include "nasm/symbols.h"

#include <stdlib.h>
#include <string.h>

#include "nasm/text.h"

const Str NASM_ABSOLUTE_SECTION = { "*abs*", 5 };

bool nasm_symbol_is_data(const NasmSymbol *symbol) {
    return symbol->kind == NASM_SYMBOL_LABEL && symbol->section.length > 0
           && !str_equal(symbol->section, NASM_ABSOLUTE_SECTION) && symbol->unit != 0;
}

bool nasm_symbol_lookup(void *context, Str name, NasmValue *value) {
    const NasmSymbolTable *table = context;
    const NasmSymbol *symbol = map_get(&table->symbols, name);
    if (symbol == nullptr || symbol->kind == NASM_SYMBOL_EXTERN
        || symbol->kind == NASM_SYMBOL_COMMON || !symbol->has_value) {
        return false;
    }
    *value = str_equal(symbol->section, NASM_ABSOLUTE_SECTION)
                 ? nasm_value_number(symbol->value)
                 : nasm_value_address(symbol->section, symbol->value);
    return true;
}

bool nasm_symbol_constant(const NasmSymbolTable *table, Str name, int64_t *value) {
    NasmValue found;
    if (!nasm_symbol_lookup((void *)table, name, &found) || found.is_address) {
        return false;
    }
    *value = found.number;
    return true;
}

/* ------------------------------------------------------------------ the builder */

/* An offset that may be unknown. */
typedef struct {
    bool is_known;
    int64_t value;
} Offset;

typedef struct {
    size_t statement;
    const NasmStatement *source;
    bool has_here;
    NasmValue here;
} DeferredEqu;

typedef struct {
    Arena *arena;
    NasmSymbolTable *table;
    Str current;                /* the current section, or NASM_ABSOLUTE_SECTION */
    Map offsets;                /* section -> Offset */
    Offset absolute;            /* inside [absolute] */
    Vec waiting_for_unit;       /* NasmSymbol *: labels before their first data */
    Vec deferred;               /* DeferredEqu */
} Builder;

static bool in_absolute(const Builder *builder) {
    return str_equal(builder->current, NASM_ABSOLUTE_SECTION);
}

static bool starts_with_any(Str name, const char *a, const char *b) {
    return str_starts_with(name, str_from_cstr(a)) || str_starts_with(name, str_from_cstr(b));
}

/* The section called `name`, created on first use. */
static NasmSection *use_section(Builder *builder, Str name) {
    NasmSection *section = map_get(&builder->table->sections, name);
    if (section == nullptr) {
        section = arena_alloc(builder->arena, sizeof *section);
        *section = (NasmSection){ .name = name,
                                  .is_nobits = starts_with_any(name, ".bss", ".tbss") };
        map_put(&builder->table->sections, name, section);
        Offset *offset = arena_alloc(builder->arena, sizeof *offset);
        *offset = (Offset){ .is_known = true, .value = 0 };
        map_put(&builder->offsets, name, offset);
    }
    return section;
}

static Offset current_offset(const Builder *builder) {
    if (in_absolute(builder)) {
        return builder->absolute;
    }
    const Offset *offset = map_get(&builder->offsets, builder->current);
    return offset != nullptr ? *offset : (Offset){ .is_known = true, .value = 0 };
}

/* $ here, if known. */
static bool here(Builder *builder, NasmValue *value) {
    if (in_absolute(builder)) {
        *value = nasm_value_number(builder->absolute.value);
        return builder->absolute.is_known;
    }
    use_section(builder, builder->current);
    Offset offset = current_offset(builder);
    *value = nasm_value_address(builder->current, offset.value);
    return offset.is_known;
}

static NasmValue section_base(const Builder *builder) {
    return in_absolute(builder) ? nasm_value_number(0) : nasm_value_address(builder->current, 0);
}

static NasmEvalResult evaluate(Builder *builder, const NasmExpr *expr, NasmValue *value,
                               Error *error) {
    NasmValue here_value;
    bool has_here = here(builder, &here_value);
    NasmValue base = section_base(builder);
    NasmEvalContext context = { .lookup = nasm_symbol_lookup, .context = builder->table,
                                .here = has_here ? &here_value : nullptr, .base = &base };
    return nasm_expr_evaluate(expr->root, &context, value, error);
}

/* A constant: fails, with the reason in `error`, when the value is unknown or an address. */
static bool evaluate_integer(Builder *builder, const NasmExpr *expr, int64_t *number,
                             Error *error) {
    NasmValue value;
    if (evaluate(builder, expr, &value, error) != NASM_EVAL_OK) {
        return false;
    }
    if (value.is_address) {
        error_set(error, "%.*s nao e constante", STR_PRINT(expr->text));
        return false;
    }
    *number = value.number;
    return true;
}

static void advance(Builder *builder, bool is_known, int64_t bytes) {
    Offset *offset = in_absolute(builder) ? &builder->absolute : nullptr;
    if (offset == nullptr) {
        use_section(builder, builder->current);
        offset = map_get(&builder->offsets, builder->current);
    }
    if (!is_known) {
        offset->is_known = false;
    } else if (offset->is_known) {
        offset->value += bytes;
    }
}

static void note_unresolved(Builder *builder, size_t statement, Str reason) {
    *(NasmUnresolved *)vec_push(&builder->table->unresolved) =
        (NasmUnresolved){ statement, reason };
}

/* ------------------------------------------------------------------ symbols */

/* Adds a symbol. A name already defined keeps its first definition (a different value is
   recorded as a redefinition), except an extern, which a local definition replaces. */
static NasmSymbol *define(Builder *builder, const NasmSymbol *symbol) {
    NasmSymbol *old = map_get(&builder->table->symbols, symbol->name);
    if (old != nullptr && old->kind != NASM_SYMBOL_EXTERN) {
        if (!str_equal(old->section, symbol->section) || old->has_value != symbol->has_value
            || (old->has_value && old->value != symbol->value)) {
            *(NasmRedefinition *)vec_push(&builder->table->redefinitions) =
                (NasmRedefinition){ symbol->name, symbol->site };
        }
        return nullptr;
    }
    NasmSymbol *added = arena_alloc(builder->arena, sizeof *added);
    *added = *symbol;
    if (old != nullptr) {
        added->visibility = NASM_VISIBILITY_EXTERN;
    }
    map_put(&builder->table->symbols, added->name, added);
    return added;
}

static void define_label(Builder *builder, size_t index, const NasmStatement *statement) {
    const NasmLabel *label = statement->label;
    if (!in_absolute(builder)) {
        use_section(builder, builder->current);
    }
    Offset offset = current_offset(builder);
    NasmSymbol symbol = {
        .name = label->name, .kind = NASM_SYMBOL_LABEL, .section = builder->current,
        .has_value = offset.is_known, .value = offset.value, .site = statement->line->site,
        .statement = index, .is_local = label->is_local, .is_special = label->is_special,
    };
    NasmSymbol *added = define(builder, &symbol);
    if (added != nullptr) {
        *(NasmSymbol **)vec_push(&builder->waiting_for_unit) = added;
    }
}

static void define_equ(Builder *builder, size_t index, const NasmStatement *statement,
                       NasmValue value) {
    NasmSymbol symbol = {
        .name = statement->label->name, .kind = NASM_SYMBOL_EQU,
        .section = value.is_address ? value.section : NASM_ABSOLUTE_SECTION,
        .has_value = true, .value = value.number, .site = statement->line->site,
        .statement = index,
    };
    define(builder, &symbol);
}

static void handle_equ(Builder *builder, size_t index, const NasmStatement *statement) {
    NasmValue here_value;
    bool has_here = here(builder, &here_value);
    NasmValue base = section_base(builder);
    NasmEvalContext context = { .lookup = nasm_symbol_lookup, .context = builder->table,
                                .here = has_here ? &here_value : nullptr, .base = &base };
    NasmValue value;
    Error error;
    switch (nasm_expr_evaluate(statement->op.value.root, &context, &value, &error)) {
    case NASM_EVAL_OK:
        define_equ(builder, index, statement, value);
        break;
    case NASM_EVAL_UNRESOLVED:
        *(DeferredEqu *)vec_push(&builder->deferred) =
            (DeferredEqu){ index, statement, has_here, here_value };
        break;
    case NASM_EVAL_INVALID:
        note_unresolved(builder, index, str_format(builder->arena, "equ: %s", error.message));
        break;
    }
}

/* Computes the deferred `equ`s, again and again while some of them get a value: each one
   computed may be what another was waiting for. `$$` is not known any more. */
static void resolve_deferred(Builder *builder) {
    Vec *deferred = &builder->deferred;
    bool progress = true;
    while (deferred->count > 0 && progress) {
        progress = false;
        size_t kept = 0;
        for (size_t i = 0; i < deferred->count; i++) {
            DeferredEqu item = *(DeferredEqu *)vec_at(deferred, i);
            NasmEvalContext context = { .lookup = nasm_symbol_lookup, .context = builder->table,
                                        .here = item.has_here ? &item.here : nullptr };
            NasmValue value;
            Error ignored;
            if (nasm_expr_evaluate(item.source->op.value.root, &context, &value, &ignored)
                == NASM_EVAL_OK) {
                define_equ(builder, item.statement, item.source, value);
                progress = true;
            } else {
                *(DeferredEqu *)vec_at(deferred, kept++) = item;
            }
        }
        deferred->count = kept;
    }
    for (size_t i = 0; i < deferred->count; i++) {
        const DeferredEqu *item = vec_at(deferred, i);
        note_unresolved(builder, item->statement,
                        str_format(builder->arena, "equ sem valor: %.*s",
                                   STR_PRINT(nasm_trim(item->source->line->text))));
    }
}

/* ------------------------------------------------------------------ directives */

static Str first_word(Str text) {
    text = nasm_trim(text);
    size_t end = 0;
    while (end < text.length && !nasm_is_space(text.data[end])) {
        end += 1;
    }
    return str_slice(text, 0, end);
}

static void put_position_once(Builder *builder, Map *map, Str name, NasmPosition site) {
    if (map_get(map, name) == nullptr) {
        NasmPosition *copy = arena_alloc(builder->arena, sizeof *copy);
        *copy = site;
        map_put(map, name, copy);
    }
}

static void handle_absolute(Builder *builder, size_t index, Str args) {
    NasmExpr expr;
    Error error;
    NasmValue value;
    if (nasm_expr_parse(builder->arena, args, (NasmNames){ 0 }, &expr, &error)
        && evaluate(builder, &expr, &value, &error) == NASM_EVAL_OK) {
        builder->absolute = (Offset){ .is_known = !value.is_address,
                                      .value = value.is_address ? 0 : value.number };
    } else {
        builder->absolute = (Offset){ .is_known = false };
        note_unresolved(builder, index, str_format(builder->arena, "absolute: %s", error.message));
    }
    builder->current = NASM_ABSOLUTE_SECTION;
}

static void handle_directive(Builder *builder, size_t index, const NasmStatement *statement) {
    const NasmOperation *op = &statement->op;
    NasmPosition site = statement->line->site;
    Str name = op->word;
    if (str_equal(name, STR_LIT("section")) || str_equal(name, STR_LIT("segment"))) {
        Str section = first_word(op->args);
        builder->current = section.length > 0 ? section : STR_LIT(".text");
        use_section(builder, builder->current);
    } else if (str_equal(name, STR_LIT("absolute"))) {
        handle_absolute(builder, index, op->args);
    } else if (str_equal(name, STR_LIT("global")) || str_equal(name, STR_LIT("extern"))) {
        bool is_global = str_equal(name, STR_LIT("global"));
        Vec names = nasm_directive_names(builder->arena, op->args);
        for (size_t i = 0; i < names.count; i++) {
            Str declared = *(Str *)vec_at(&names, i);
            put_position_once(builder, is_global ? &builder->table->globals
                                                 : &builder->table->externs, declared, site);
            if (!is_global && map_get(&builder->table->symbols, declared) == nullptr) {
                NasmSymbol *symbol = arena_alloc(builder->arena, sizeof *symbol);
                *symbol = (NasmSymbol){ .name = declared, .kind = NASM_SYMBOL_EXTERN,
                                        .site = site, .statement = index,
                                        .visibility = NASM_VISIBILITY_EXTERN };
                map_put(&builder->table->symbols, declared, symbol);
            }
        }
    } else if (str_equal(name, STR_LIT("common"))) {
        Str declared = first_word(op->args);
        const char *colon = memchr(declared.data, ':', declared.length);
        if (colon != nullptr) {
            declared = str_slice(declared, 0, (size_t)(colon - declared.data));
        }
        if (first_word(op->args).length > 0
            && map_get(&builder->table->symbols, declared) == nullptr) {
            NasmSymbol *symbol = arena_alloc(builder->arena, sizeof *symbol);
            *symbol = (NasmSymbol){ .name = declared, .kind = NASM_SYMBOL_COMMON, .site = site,
                                    .statement = index, .visibility = NASM_VISIBILITY_GLOBAL };
            map_put(&builder->table->symbols, declared, symbol);
        }
    }
}

/* ------------------------------------------------------------------ bytes */

/* The bytes one statement takes, or false when unknown. */
static bool statement_size(Builder *builder, size_t index, const NasmOperation *op,
                           int64_t *size, int *unit) {
    *unit = 0;
    Error error;
    switch (op->kind) {
    case NASM_OP_DATA:
        *unit = op->unit;
        *size = (int64_t)nasm_data_size_once(op);
        return true;
    case NASM_OP_RESERVE: {
        *unit = op->unit;
        int64_t count;
        if (!evaluate_integer(builder, &op->count, &count, &error)) {
            note_unresolved(builder, index, str_format(builder->arena, "%.*s: %s",
                                                       STR_PRINT(op->word), error.message));
            return false;
        }
        *size = op->unit * count;
        return true;
    }
    case NASM_OP_INSTRUCTION:
        if (str_equal(op->word, STR_LIT("nop")) && op->operand_count == 0
            && op->prefix_count == 0) {
            *size = 1;
            return true;
        }
        if (!in_absolute(builder)) {
            use_section(builder, builder->current)->has_code = true;
        }
        return false;
    default:                    /* incbin */
        note_unresolved(builder, index, STR_LIT("incbin: tamanho nao calculado"));
        return false;
    }
}

static void emit(Builder *builder, size_t index, const NasmOperation *op) {
    bool times_known = true;
    int64_t times = 1;
    if (op->times != nullptr) {
        Error error;
        if (!evaluate_integer(builder, op->times, &times, &error)) {
            note_unresolved(builder, index, str_format(builder->arena, "times: %s", error.message));
            times_known = false;
        } else if (times < 0) {
            note_unresolved(builder, index,
                            str_format(builder->arena, "times negativo (%lld)", (long long)times));
            times = 0;
        }
    }
    int64_t size = 0;
    int unit = 0;
    bool size_known = statement_size(builder, index, op, &size, &unit);
    bool total_known = size_known && times_known;
    int64_t total = total_known ? size * times : 0;
    if (!total_known || total != 0) {
        for (size_t i = 0; i < builder->waiting_for_unit.count; i++) {
            (*(NasmSymbol **)vec_at(&builder->waiting_for_unit, i))->unit = unit;
        }
        builder->waiting_for_unit.count = 0;
    }
    advance(builder, total_known, total);
}

static void handle_statement(Builder *builder, size_t index, const NasmStatement *statement) {
    const NasmOperation *op = &statement->op;
    NasmPlacement *placement = vec_push(&builder->table->placement);
    if (op->kind == NASM_OP_DIRECTIVE) {
        handle_directive(builder, index, statement);
    }
    Offset offset = current_offset(builder);
    *placement = (NasmPlacement){ builder->current, offset.is_known, offset.value };
    if (op->kind == NASM_OP_DIRECTIVE) {
        return;
    }

    if (statement->label != nullptr && op->kind != NASM_OP_EQU) {
        define_label(builder, index, statement);
    }
    switch (op->kind) {
    case NASM_OP_EQU:
        handle_equ(builder, index, statement);
        break;
    case NASM_OP_DATA:
    case NASM_OP_RESERVE:
    case NASM_OP_INCBIN:
    case NASM_OP_INSTRUCTION:
        emit(builder, index, op);
        break;
    case NASM_OP_UNKNOWN:
        note_unresolved(builder, index, str_format(builder->arena, "linha nao reconhecida: %.*s",
                                                   STR_PRINT(op->text)));
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ sizes and strucs */

typedef struct {
    int64_t value;
    NasmSymbol *symbol;
} Placed;

static int compare_placed(const void *a, const void *b) {
    const Placed *x = a;
    const Placed *y = b;
    if (x->value != y->value) {
        return x->value < y->value ? -1 : 1;
    }
    return x->symbol->statement < y->symbol->statement ? -1
           : x->symbol->statement > y->symbol->statement ? 1 : 0;
}

static void size_labels_of(Builder *builder, const NasmSection *section) {
    Vec labels;
    vec_init(&labels, builder->arena, sizeof(Placed));
    const Map *symbols = &builder->table->symbols;
    for (size_t i = 0; i < symbols->entries.count; i++) {
        NasmSymbol *symbol = ((MapEntry *)vec_at(&symbols->entries, i))->value;
        if (symbol->kind == NASM_SYMBOL_LABEL && str_equal(symbol->section, section->name)
            && symbol->has_value && !symbol->is_special) {
            *(Placed *)vec_push(&labels) = (Placed){ symbol->value, symbol };
        }
    }
    Placed *sorted = labels.items;
    qsort(sorted, labels.count, sizeof *sorted, compare_placed);
    for (size_t k = 0; k < labels.count; k++) {
        NasmSymbol *symbol = sorted[k].symbol;
        bool has_stop = section->has_size;
        int64_t stop = section->size;
        for (size_t j = k + 1; j < labels.count; j++) {
            if (sorted[j].value > sorted[k].value && (symbol->is_local || !sorted[j].symbol->is_local)) {
                has_stop = true;
                stop = sorted[j].value;
                break;
            }
        }
        symbol->has_size = has_stop;
        symbol->size = has_stop ? stop - sorted[k].value : 0;
    }
}

static void build_struc(Builder *builder, NasmSymbol *struc_label, int64_t size) {
    NasmSymbolTable *table = builder->table;
    Str prefix = str_format(builder->arena, "%.*s.", STR_PRINT(struc_label->name));
    Vec members;
    vec_init(&members, builder->arena, sizeof(Placed));
    for (size_t i = 0; i < table->symbols.entries.count; i++) {
        NasmSymbol *field = ((MapEntry *)vec_at(&table->symbols.entries, i))->value;
        if (str_starts_with(field->name, prefix)
            && str_equal(field->section, NASM_ABSOLUTE_SECTION) && field->is_local
            && field->has_value) {
            *(Placed *)vec_push(&members) = (Placed){ field->value, field };
        }
    }
    Placed *sorted = members.items;
    qsort(sorted, members.count, sizeof *sorted, compare_placed);

    NasmStruc *struc = arena_alloc(builder->arena, sizeof *struc);
    *struc = (NasmStruc){ .name = struc_label->name, .size = size, .site = struc_label->site };
    vec_init(&struc->fields, builder->arena, sizeof(NasmField));
    int64_t start = struc_label->value;
    for (size_t k = 0; k < members.count; k++) {
        NasmSymbol *field = sorted[k].symbol;
        int64_t stop = k + 1 < members.count ? sorted[k + 1].value : start + size;
        field->has_size = true;
        field->size = stop - sorted[k].value;
        *(NasmField *)vec_push(&struc->fields) = (NasmField){
            .name = str_slice(field->name, prefix.length, field->name.length),
            .offset = sorted[k].value - start, .size = field->size, .unit = field->unit,
            .site = field->site };
    }
    struc_label->has_size = true;
    struc_label->size = size;
    map_put(&table->strucs, struc->name, struc);
}

/* A struc is an absolute label NAME with a NAME_size constant; its fields are the local
   absolute labels NAME.x. */
static void find_strucs(Builder *builder) {
    NasmSymbolTable *table = builder->table;
    size_t count = table->symbols.entries.count;
    for (size_t i = 0; i < count; i++) {
        NasmSymbol *symbol = ((MapEntry *)vec_at(&table->symbols.entries, i))->value;
        if (symbol->kind != NASM_SYMBOL_LABEL
            || !str_equal(symbol->section, NASM_ABSOLUTE_SECTION) || symbol->is_local
            || symbol->is_special || !symbol->has_value) {
            continue;
        }
        int64_t size;
        Str size_name = str_format(builder->arena, "%.*s_size", STR_PRINT(symbol->name));
        if (nasm_symbol_constant(table, size_name, &size)) {
            build_struc(builder, symbol, size);
        }
    }
}

static void finish(Builder *builder) {
    NasmSymbolTable *table = builder->table;
    for (size_t i = 0; i < table->sections.entries.count; i++) {
        NasmSection *section = ((MapEntry *)vec_at(&table->sections.entries, i))->value;
        const Offset *offset = map_get(&builder->offsets, section->name);
        section->has_size = !section->has_code && offset->is_known;
        section->size = section->has_size ? offset->value : 0;
    }
    for (size_t i = 0; i < table->globals.entries.count; i++) {
        Str name = ((MapEntry *)vec_at(&table->globals.entries, i))->key;
        NasmSymbol *symbol = map_get(&table->symbols, name);
        if (symbol != nullptr && symbol->kind != NASM_SYMBOL_EXTERN) {
            symbol->visibility = NASM_VISIBILITY_GLOBAL;
        }
    }
    for (size_t i = 0; i < table->sections.entries.count; i++) {
        size_labels_of(builder, ((MapEntry *)vec_at(&table->sections.entries, i))->value);
    }
    find_strucs(builder);
}

void nasm_build_symbols(Arena *arena, const NasmPreprocessed *preprocessed, Vec statements,
                        NasmSymbolTable *table) {
    *table = (NasmSymbolTable){ .preprocessed = preprocessed, .statements = statements };
    map_init(&table->sections, arena);
    map_init(&table->symbols, arena);
    map_init(&table->strucs, arena);
    map_init(&table->globals, arena);
    map_init(&table->externs, arena);
    vec_init(&table->placement, arena, sizeof(NasmPlacement));
    vec_init(&table->unresolved, arena, sizeof(NasmUnresolved));
    vec_init(&table->redefinitions, arena, sizeof(NasmRedefinition));

    Builder builder = { .arena = arena, .table = table, .current = STR_LIT(".text"),
                        .absolute = { .is_known = true, .value = 0 } };
    map_init(&builder.offsets, arena);
    vec_init(&builder.waiting_for_unit, arena, sizeof(NasmSymbol *));
    vec_init(&builder.deferred, arena, sizeof(DeferredEqu));
    for (size_t i = 0; i < statements.count; i++) {
        handle_statement(&builder, i, vec_at(&statements, i));
    }
    resolve_deferred(&builder);
    finish(&builder);
}

bool nasm_load_unit(Arena *arena, const NasmUnit *unit, NasmSymbolTable *table, Error *error) {
    NasmPreprocessed *preprocessed = arena_alloc(arena, sizeof *preprocessed);
    if (!nasm_preprocess(arena, unit, preprocessed, error)) {
        return false;
    }
    Vec statements = nasm_parse_lines(arena, &preprocessed->lines);
    nasm_build_symbols(arena, preprocessed, statements, table);
    return true;
}
