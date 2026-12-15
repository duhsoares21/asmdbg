/*
 * tests/nasm_tool.c — the C front end for tests/test_core_nasm.py, which prints the same dump
 * from the Python front end and compares the two.
 *
 *     nasm_tool words FILE     one word a line: is it a mnemonic, a prefix, a register?
 *     nasm_tool exprs FILE     one expression a line: its tree as text, symbols, value
 *     nasm_tool lines FILE     the lines as `nasm -E` output: their statements
 *     nasm_tool unit FILE      FILE is JSON {source, cwd, format, defines, include_dirs, nasm}:
 *                              the whole front end (scan, lines, statements, symbol table)
 *     nasm_tool project FILE   FILE is JSON with the fields of NasmProjectSources: its units
 *
 * Paths are printed in lower case and numbers as unsigned 64-bit, so that differences the
 * comparison does not care about (case of a path, Python's unbounded integers) do not show.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "base/json.h"
#include "nasm/eval.h"
#include "nasm/keywords.h"
#include "nasm/parser.h"
#include "nasm/symbols.h"
#include "nasm/text.h"

static void print_str(Str text) {
    fwrite(text.data, 1, text.length, stdout);
}

static void print_path(Str path) {
    for (size_t i = 0; i < path.length; i++) {
        char c = path.data[i];
        putchar(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
}

static void print_position(NasmPosition position) {
    print_path(position.file);
    printf(":%d", position.line);
}

static void print_hex(Str bytes) {
    for (size_t i = 0; i < bytes.length; i++) {
        printf("%02x", (unsigned char)bytes.data[i]);
    }
}

static const char *maybe_text(NasmMaybe value) {
    return value == NASM_YES ? "1" : value == NASM_NO ? "0" : "?";
}

/* ------------------------------------------------------------------ words and expressions */

static void dump_words(Arena *arena, Str text) {
    NasmKeywords keywords;
    nasm_keywords_init(&keywords, arena);
    size_t at = 0;
    Str word;
    while (nasm_next_line(text, &at, &word)) {
        Str lower = nasm_lower(arena, word);
        printf("%d %d ", nasm_is_mnemonic(&keywords, lower), nasm_is_prefix(lower));
        NasmRegister reg;
        if (nasm_register_find(word, &reg)) {
            print_str(nasm_register_bank_name(reg.bank));
            printf(" %d %s %d\n", reg.width, reg.family, reg.is_high);
        } else {
            printf("-\n");
        }
    }
}

/* Symbols the expression test knows. */
static bool test_lookup(void *context, Str name, NasmValue *value) {
    (void)context;
    if (str_equal(name, STR_LIT("msg"))) {
        *value = nasm_value_address(STR_LIT(".data"), 4);
    } else if (str_equal(name, STR_LIT("msg_end"))) {
        *value = nasm_value_address(STR_LIT(".data"), 20);
    } else if (str_equal(name, STR_LIT("main.loop"))) {
        *value = nasm_value_address(STR_LIT(".text"), 8);
    } else if (str_equal(name, STR_LIT("size"))) {
        *value = nasm_value_number(10);
    } else {
        return false;
    }
    return true;
}

static void dump_exprs(Arena *arena, Str text) {
    size_t at = 0;
    Str line;
    while (nasm_next_line(text, &at, &line)) {
        NasmExpr expr;
        Error error;
        NasmNames names = { .local_parent = STR_LIT("main"), .registers = true };
        if (!nasm_expr_parse(arena, line, names, &expr, &error)) {
            printf("err %s\n", error.message);
            continue;
        }
        printf("ok ");
        print_str(nasm_node_text(arena, expr.root));
        printf(" |");
        Vec symbols = nasm_node_symbols(arena, expr.root);
        for (size_t i = 0; i < symbols.count; i++) {
            printf(" ");
            print_str(*(Str *)vec_at(&symbols, i));
        }
        printf(" | %d | ", nasm_node_has_register(expr.root));
        NasmValue here = nasm_value_address(STR_LIT(".text"), 100);
        NasmValue base = nasm_value_address(STR_LIT(".text"), 0);
        NasmEvalContext context = { .lookup = test_lookup, .here = &here, .base = &base };
        NasmValue value;
        switch (nasm_expr_evaluate(expr.root, &context, &value, &error)) {
        case NASM_EVAL_OK:
            if (value.is_address) {
                printf("a ");
                print_str(value.section);
                printf(" %llu\n", (unsigned long long)value.number);
            } else {
                printf("n %llu\n", (unsigned long long)value.number);
            }
            break;
        case NASM_EVAL_UNRESOLVED:
            printf("? %s\n", error.message);
            break;
        case NASM_EVAL_INVALID:
            printf("! %s\n", error.message);
            break;
        }
    }
}

/* ------------------------------------------------------------------ statements */

static void print_expr(Arena *arena, const NasmExpr *expr) {
    if (expr == nullptr || expr->root == nullptr) {
        printf("-");
        return;
    }
    print_str(expr->text);
    printf("=");
    print_str(nasm_node_text(arena, expr->root));
}

static void print_register(const NasmRegister *reg) {
    printf("%s", reg == nullptr ? "-" : reg->name);
}

static void print_operand(Arena *arena, const NasmOperand *operand) {
    static const char *const jumps[] = { "-", "short", "near", "far" };
    switch (operand->kind) {
    case NASM_OPERAND_REGISTER:
        printf("R:%s:", operand->reg.name);
        print_str(operand->text);
        break;
    case NASM_OPERAND_IMMEDIATE:
        printf("I:");
        print_expr(arena, &operand->expr);
        printf(":%d:%d:%s", operand->size, operand->is_strict, jumps[operand->jump]);
        break;
    case NASM_OPERAND_MEMORY: {
        const NasmMemory *memory = &operand->memory;
        printf("M:%d:", operand->size);
        print_register(memory->base);
        printf(":");
        print_register(memory->index);
        printf(":%d:", memory->scale);
        print_expr(arena, memory->displacement);
        printf(":");
        print_register(memory->segment);
        printf(":%d:", memory->is_rip_relative);
        print_str(operand->text);
        break;
    }
    }
}

static void print_operation(Arena *arena, const NasmOperation *op) {
    switch (op->kind) {
    case NASM_OP_NONE:
        printf("none");
        break;
    case NASM_OP_INSTRUCTION:
        printf("ins ");
        print_str(op->word);
        printf(" prefixes=");
        for (size_t i = 0; i < op->prefix_count; i++) {
            printf(i > 0 ? "," : "");
            print_str(op->prefixes[i]);
        }
        printf(" times=");
        print_expr(arena, op->times);
        for (size_t i = 0; i < op->operand_count; i++) {
            printf(" [");
            print_operand(arena, &op->operands[i]);
            printf("]");
        }
        break;
    case NASM_OP_DATA:
        printf("data ");
        print_str(op->word);
        printf(" %d times=", op->unit);
        print_expr(arena, op->times);
        for (size_t i = 0; i < op->item_count; i++) {
            const NasmDataItem *item = &op->items[i];
            static const char *const kinds[] = { "expr", "str", "float", "uninit" };
            printf(" [%s:", kinds[item->kind]);
            print_str(item->text);
            printf(":");
            if (item->kind == NASM_ITEM_EXPR) {
                print_expr(arena, &item->expr);
            } else if (item->kind == NASM_ITEM_STRING) {
                print_hex(item->bytes);
            }
            printf("]");
        }
        printf(" once=%llu", (unsigned long long)nasm_data_size_once(op));
        break;
    case NASM_OP_RESERVE:
        printf("res ");
        print_str(op->word);
        printf(" %d count=", op->unit);
        print_expr(arena, &op->count);
        printf(" times=");
        print_expr(arena, op->times);
        break;
    case NASM_OP_INCBIN:
        printf("incbin ");
        print_str(op->args);
        printf(" times=");
        print_expr(arena, op->times);
        break;
    case NASM_OP_EQU:
        printf("equ ");
        print_expr(arena, &op->value);
        break;
    case NASM_OP_DIRECTIVE: {
        printf("dir ");
        print_str(op->word);
        printf(" %d ", op->is_bracketed);
        print_str(op->args);
        Vec names = nasm_directive_names(arena, op->args);
        printf(" names=");
        for (size_t i = 0; i < names.count; i++) {
            printf(i > 0 ? "," : "");
            print_str(*(Str *)vec_at(&names, i));
        }
        break;
    }
    case NASM_OP_UNKNOWN:
        printf("unknown ");
        print_str(op->text);
        printf(" | ");
        print_str(op->reason);
        break;
    }
}

static void print_statement(Arena *arena, size_t index, const NasmStatement *statement) {
    printf("statement %zu ", index);
    if (statement->label != nullptr) {
        const NasmLabel *label = statement->label;
        print_str(label->name);
        printf(":%d%d%d ", label->is_local, label->has_colon, label->is_special);
    } else {
        printf("- ");
    }
    print_operation(arena, &statement->op);
    printf("\n");
}

static void dump_lines(Arena *arena, Str text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(NasmLine));
    size_t at = 0;
    Str raw;
    int number = 0;
    while (nasm_next_line(text, &at, &raw)) {
        number += 1;
        NasmPosition position = { STR_LIT("x"), number };
        *(NasmLine *)vec_push(&lines) = (NasmLine){ raw, position, position, false };
    }
    Vec statements = nasm_parse_lines(arena, &lines);
    for (size_t i = 0; i < statements.count; i++) {
        print_statement(arena, i, vec_at(&statements, i));
    }
}

/* ------------------------------------------------------------------ the whole unit */

static void dump_scan(const NasmDirectiveScan *scan) {
    for (size_t i = 0; i < scan->files.count; i++) {
        printf("file ");
        print_path(*(Str *)vec_at(&scan->files, i));
        printf("\n");
    }
    for (size_t i = 0; i < scan->directives.count; i++) {
        const NasmDirective *d = vec_at(&scan->directives, i);
        printf("directive ");
        print_str(d->name);
        printf(" %s %d ", maybe_text(d->is_active), d->branch);
        print_position(d->position);
        printf(" ");
        print_path(d->target.length > 0 ? d->target : STR_LIT("-"));
        printf(" ");
        print_str(d->args);
        printf("\n");
    }
    for (size_t i = 0; i < scan->branches.count; i++) {
        const NasmBranch *b = vec_at(&scan->branches, i);
        printf("branch ");
        print_path(b->file);
        printf(" %d %d %d %s", b->start, b->end, b->parent, maybe_text(b->is_active));
        for (size_t j = 0; j < b->content.count; j++) {
            printf("%s%d", j == 0 ? " " : ",", *(int *)vec_at(&b->content, j));
        }
        printf("\n");
    }
    for (size_t i = 0; i < scan->macros.count; i++) {
        const NasmMacro *m = vec_at(&scan->macros, i);
        printf("macro ");
        print_str(m->name);
        printf(" ");
        print_position(m->position);
        printf(" %d %s ", m->end, maybe_text(m->is_active));
        print_str(m->params);
        printf("\n");
    }
    for (size_t i = 0; i < scan->missing_includes.count; i++) {
        const NasmMissingInclude *missing = vec_at(&scan->missing_includes, i);
        printf("missing ");
        print_position(missing->position);
        printf(" ");
        print_str(missing->args);
        printf("\n");
    }
}

static int compare_positions(const void *a, const void *b) {
    const NasmPosition *x = a;
    const NasmPosition *y = b;
    Str fx = x->file;
    Str fy = y->file;
    for (size_t i = 0; i < fx.length && i < fy.length; i++) {
        char cx = fx.data[i] >= 'A' && fx.data[i] <= 'Z' ? fx.data[i] + 32 : fx.data[i];
        char cy = fy.data[i] >= 'A' && fy.data[i] <= 'Z' ? fy.data[i] + 32 : fy.data[i];
        if (cx != cy) {
            return (unsigned char)cx < (unsigned char)cy ? -1 : 1;
        }
    }
    if (fx.length != fy.length) {
        return fx.length < fy.length ? -1 : 1;
    }
    return x->line - y->line;
}

static void dump_invocations(const NasmDirectiveScan *scan) {
    NasmPosition *sorted = scan->invocations.items;
    qsort(sorted, scan->invocations.count, sizeof *sorted, compare_positions);
    for (size_t i = 0; i < scan->invocations.count; i++) {
        if (i > 0 && compare_positions(&sorted[i - 1], &sorted[i]) == 0) {
            continue;
        }
        printf("invocation ");
        print_position(sorted[i]);
        printf("\n");
    }
}

static void print_optional(bool has_value, int64_t value) {
    if (has_value) {
        printf("%llu", (unsigned long long)value);
    } else {
        printf("-");
    }
}

static void dump_table(Arena *arena, const NasmSymbolTable *table) {
    static const char *const kinds[] = { "label", "equ", "extern", "common" };
    static const char *const visibilities[] = { "local", "global", "extern" };
    for (size_t i = 0; i < table->statements.count; i++) {
        print_statement(arena, i, vec_at(&table->statements, i));
    }
    for (size_t i = 0; i < table->sections.entries.count; i++) {
        const NasmSection *s = ((MapEntry *)vec_at(&table->sections.entries, i))->value;
        printf("section ");
        print_str(s->name);
        printf(" %d %d ", s->is_nobits, s->has_code);
        print_optional(s->has_size, s->size);
        printf("\n");
    }
    for (size_t i = 0; i < table->symbols.entries.count; i++) {
        const NasmSymbol *s = ((MapEntry *)vec_at(&table->symbols.entries, i))->value;
        printf("symbol ");
        print_str(s->name);
        printf(" %s %s ", kinds[s->kind], visibilities[s->visibility]);
        print_str(s->section.length > 0 ? s->section : STR_LIT("-"));
        printf(" ");
        print_optional(s->has_value, s->value);
        printf(" ");
        print_position(s->site);
        printf(" %zu %d %d ", s->statement, s->is_local, s->is_special);
        print_optional(s->has_size, s->size);
        printf(" %d %d\n", s->unit, nasm_symbol_is_data(s));
    }
    for (size_t i = 0; i < table->strucs.entries.count; i++) {
        const NasmStruc *s = ((MapEntry *)vec_at(&table->strucs.entries, i))->value;
        printf("struc ");
        print_str(s->name);
        printf(" %lld ", (long long)s->size);
        print_position(s->site);
        printf("\n");
        for (size_t j = 0; j < s->fields.count; j++) {
            const NasmField *f = vec_at(&s->fields, j);
            printf("  field ");
            print_str(f->name);
            printf(" %lld %lld %d ", (long long)f->offset, (long long)f->size, f->unit);
            print_position(f->site);
            printf("\n");
        }
    }
    const Map *declared[2] = { &table->globals, &table->externs };
    for (int k = 0; k < 2; k++) {
        for (size_t i = 0; i < declared[k]->entries.count; i++) {
            const MapEntry *entry = vec_at(&declared[k]->entries, i);
            printf("%s ", k == 0 ? "global" : "extern");
            print_str(entry->key);
            printf(" ");
            print_position(*(NasmPosition *)entry->value);
            printf("\n");
        }
    }
    for (size_t i = 0; i < table->placement.count; i++) {
        const NasmPlacement *p = vec_at(&table->placement, i);
        printf("placement %zu ", i);
        print_str(p->section);
        printf(" ");
        print_optional(p->has_offset, p->offset);
        printf("\n");
    }
    for (size_t i = 0; i < table->unresolved.count; i++) {
        const NasmUnresolved *u = vec_at(&table->unresolved, i);
        printf("unresolved %zu ", u->statement);
        print_str(u->reason);
        printf("\n");
    }
    for (size_t i = 0; i < table->redefinitions.count; i++) {
        const NasmRedefinition *r = vec_at(&table->redefinitions, i);
        printf("redefined ");
        print_str(r->name);
        printf(" ");
        print_position(r->site);
        printf("\n");
    }
}

static Str json_string(const Value *object, const char *key) {
    const Value *value = value_object_get(object, str_from_cstr(key));
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

static void json_strings(const Value *object, const char *key, Vec *out) {
    const Value *array = value_object_get(object, str_from_cstr(key));
    for (size_t i = 0; array != nullptr && i < array->items.count; i++) {
        *(Str *)vec_push(out) = value_array_at(array, i)->string;
    }
}

static int dump_unit(Arena *arena, Str text) {
    Value *config;
    Error error;
    if (!json_parse(arena, text, &config, &error)) {
        printf("erro: %s\n", error.message);
        return 1;
    }
    NasmUnit unit;
    nasm_unit_init(&unit, arena);
    unit.source = json_string(config, "source");
    unit.cwd = json_string(config, "cwd");
    unit.format = json_string(config, "format");
    unit.nasm = json_string(config, "nasm");
    json_strings(config, "defines", &unit.defines);
    json_strings(config, "include_dirs", &unit.include_dirs);

    NasmSymbolTable table;
    if (!nasm_load_unit(arena, &unit, &table, &error)) {
        printf("erro: %s\n", error.message);
        return 0;
    }
    const NasmPreprocessed *pp = table.preprocessed;
    dump_scan(&pp->scan);
    dump_invocations(&pp->scan);
    for (size_t i = 0; i < pp->conflicts.count; i++) {
        const NasmConflict *c = vec_at(&pp->conflicts, i);
        printf("conflict ");
        print_path(c->file);
        printf(" %d %d %d\n", c->line, c->predicted, c->observed);
    }
    for (size_t i = 0; i < pp->lines.count; i++) {
        const NasmLine *line = vec_at(&pp->lines, i);
        printf("line %zu ", i);
        print_position(line->position);
        printf(" ");
        print_position(line->site);
        printf(" %d ", line->is_expansion);
        print_str(line->text);
        printf("\n");
    }
    dump_table(arena, &table);
    return 0;
}

static const char *const ORIGINS[] = { "config", "compile_commands" };

/* A path with forward slashes turned back, as Python's Path prints it. */
static void print_windows_path(Str path) {
    for (size_t i = 0; i < path.length; i++) {
        char c = path.data[i];
        putchar(c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
}

static void print_strings(const char *label, const Vec *strings) {
    printf(" %s=", label);
    for (size_t i = 0; i < strings->count; i++) {
        printf(i > 0 ? "|" : "");
        print_str(*(Str *)vec_at(strings, i));
    }
}

static int dump_project(Arena *arena, Str text) {
    Value *config;
    Error error;
    if (!json_parse(arena, text, &config, &error)) {
        printf("erro: %s\n", error.message);
        return 1;
    }
    NasmProjectSources project = {
        .root = json_string(config, "root"), .cwd = json_string(config, "cwd"),
        .build_dir = json_string(config, "build_dir"), .format = json_string(config, "format"),
        .nasm = json_string(config, "nasm"), .toolchain_nasm = json_string(config, "toolchain_nasm"),
    };
    Vec *lists[] = { &project.sources, &project.defines, &project.include_dirs, &project.nasm_flags };
    const char *keys[] = { "sources", "defines", "include_dirs", "nasm_flags" };
    for (size_t i = 0; i < 4; i++) {
        vec_init(lists[i], arena, sizeof(Str));
        json_strings(config, keys[i], lists[i]);
    }
    Vec units;
    if (!nasm_load_units(arena, &project, &units, &error)) {
        printf("erro: %s\n", error.message);
        return 0;
    }
    for (size_t i = 0; i < units.count; i++) {
        const NasmUnit *unit = vec_at(&units, i);
        printf("unit ");
        print_windows_path(unit->source);
        printf(" cwd=");
        print_windows_path(unit->cwd);
        printf(" format=");
        print_str(unit->format);
        print_strings("defines", &unit->defines);
        print_strings("include", &unit->include_dirs);
        print_strings("flags", &unit->build_flags);
        printf(" nasm=");
        print_windows_path(unit->nasm);
        printf(" origin=%s\n", ORIGINS[unit->origin]);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "uso: nasm_tool words|exprs|lines|unit|project ARQUIVO\n");
        return 2;
    }
    Arena arena;
    arena_init(&arena, 1 << 20);
    Str text;
    Error error;
    if (!file_read_all(&arena, str_from_cstr(argv[2]), &text, &error)) {
        printf("erro: %s\n", error.message);
        return 1;
    }
    int status = 0;
    if (strcmp(argv[1], "words") == 0) {
        dump_words(&arena, text);
    } else if (strcmp(argv[1], "exprs") == 0) {
        dump_exprs(&arena, text);
    } else if (strcmp(argv[1], "lines") == 0) {
        dump_lines(&arena, text);
    } else if (strcmp(argv[1], "unit") == 0) {
        status = dump_unit(&arena, text);
    } else if (strcmp(argv[1], "project") == 0) {
        status = dump_project(&arena, text);
    } else {
        status = 2;
    }
    fflush(stdout);
    arena_free(&arena);
    return status;
}
