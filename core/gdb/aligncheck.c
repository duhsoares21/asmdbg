/*
 * gdb/aligncheck.c — the runtime alignment checker and typed watchpoints. See aligncheck.h.
 */
#include "gdb/aligncheck.h"

#include "analysis/program.h"
#include "base/file.h"

/* The map line of a statement, or nullptr. */
static const NasmSourceLine *line_of(const GdbSession *session, size_t unit, size_t statement) {
    const Vec *lines = &session->source_map->map.lines;
    for (size_t i = 0; i < lines->count; i++) {
        const NasmSourceLine *line = vec_at(lines, i);
        if ((size_t)line->unit == unit && (size_t)line->statement == statement) {
            return line;
        }
    }
    return nullptr;
}

static bool address_of(const GdbSession *session, size_t unit, size_t statement,
                       uint64_t *address) {
    const NasmSourceLine *line = line_of(session, unit, statement);
    return line != nullptr && nasm_srcmap_address(&session->source_map->map, line, address);
}

static void plan(GdbAlignmentChecker *checker) {
    GdbSession *session = checker->session;
    const Program *program = &gdb_session_analysis(session)->program;
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        uint64_t address;
        if (function->entry != PROGRAM_NONE
            && address_of(session, function->unit, function->entry, &address)) {
            *(GdbProbe *)vec_push(&checker->probes) = (GdbProbe){
                GDB_PROBE_ENTRY, address, function->unit, function->entry, function->name,
                { 0 }, 0, { 0 } };
        }
    }
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                size_t i = *(size_t *)vec_at(order, k);
                const NasmOperation *op = program_instruction(program, u, i);
                if (op == nullptr || !str_equal(op->word, STR_LIT("call"))) {
                    continue;
                }
                Target target = program_target(program, u, op);
                uint64_t address;
                if ((target.kind != TARGET_EXTERNAL && target.kind != TARGET_INDIRECT)
                    || !address_of(session, u, i, &address)) {
                    continue;
                }
                const Function *owner = program_owner(program, u, i);
                *(GdbProbe *)vec_push(&checker->probes) = (GdbProbe){
                    GDB_PROBE_CALL, address, u, i, owner != nullptr ? owner->name : STR_LIT("?"),
                    target.name.length > 0 ? target.name : STR_LIT("(indireto)"), 0, { 0 } };
            }
        }
    }
}

bool gdb_align_init(GdbAlignmentChecker *checker, GdbSession *session, Arena *arena,
                    int max_good_hits, Error *error) {
    if (session->source_map == nullptr) {
        error_set(error, "--check-alignment precisa do asmdbg.toml do projeto (--config)");
        return false;
    }
    *checker = (GdbAlignmentChecker){ .session = session, .max_good_hits = max_good_hits };
    vec_init(&checker->probes, arena, sizeof(GdbProbe));
    vec_init(&checker->violations, arena, sizeof(GdbViolation));
    return true;
}

static GdbProbe *probe_of(GdbAlignmentChecker *checker, Str breakpoint) {
    for (size_t i = 0; i < checker->probes.count; i++) {
        GdbProbe *probe = vec_at(&checker->probes, i);
        if (probe->breakpoint.length > 0 && str_equal(probe->breakpoint, breakpoint)) {
            return probe;
        }
    }
    return nullptr;
}

static void record_violation(GdbAlignmentChecker *checker, Arena *arena, const GdbProbe *probe,
                             uint64_t rsp) {
    GdbSession *session = checker->session;
    const NasmSourceLine *line = line_of(session, probe->unit, probe->statement);
    Vec frames;
    Error error;
    Vec chain;
    vec_init(&chain, arena, sizeof(Str));
    if (gdb_session_full_backtrace(session, arena, 16, &frames, &error)) {
        for (size_t f = 0; f < frames.count; f++) {
            Str function = ((GdbFrame *)vec_at(&frames, f))->function;
            *(Str *)vec_push(&chain) = function.length > 0 ? function : STR_LIT("??");
        }
    }
    Str file = line->file;
    if (session->project != nullptr) {
        Str relative = file_relative_path(arena, file, session->project->root);
        if (!str_starts_with(relative, STR_LIT("..")) && !file_is_absolute(relative)) {
            file = relative;
        }
    }
    char *slashed = (char *)str_copy(arena, file).data;
    for (size_t i = 0; i < file.length; i++) {
        if (slashed[i] == '\\') {
            slashed[i] = '/';
        }
    }
    *(GdbViolation *)vec_push(&checker->violations) = (GdbViolation){
        probe->kind, { slashed, file.length }, line->line, probe->function, rsp, probe->target,
        chain };
}

bool gdb_align_run(GdbAlignmentChecker *checker, Arena *arena, double timeout, GdbStop *stop,
                   Error *error) {
    GdbSession *session = checker->session;
    if (!gdb_session_start(session, arena, timeout, stop, error)) {
        return false;
    }
    if (gdb_stop_exited(stop) || gdb_stop_crashed(stop)) {
        return true;
    }
    plan(checker);
    for (size_t i = 0; i < checker->probes.count; i++) {
        GdbProbe *probe = vec_at(&checker->probes, i);
        MiRecord answer;
        Error ignored;
        Str command = str_format(arena, "-break-insert *0x%llx", (unsigned long long)probe->address);
        if (gdb_session_command(session, arena, command, 30.0, &answer, &ignored)) {
            probe->breakpoint = str_copy(arena, mi_string(mi_member(answer.data, "bkpt"), "number"));
        }
    }
    for (;;) {
        if (!gdb_session_execute(session, arena, GDB_CONTINUE, timeout, stop, error)) {
            return false;
        }
        GdbProbe *probe = str_equal(stop->reason, STR_LIT("breakpoint-hit"))
                              ? probe_of(checker, stop->breakpoint) : nullptr;
        if (probe == nullptr) {
            return true;
        }
        checker->hits += 1;
        probe->hits += 1;
        Str text;
        Error ignored;
        uint64_t rsp = 0;
        bool has_rsp = gdb_session_evaluate(session, arena, STR_LIT("$rsp"), &text, &ignored)
                       && mi_number(text, &rsp);
        bool is_aligned = has_rsp && rsp % 16 == (probe->kind == GDB_PROBE_ENTRY ? 8u : 0u);
        if (!is_aligned && has_rsp) {
            record_violation(checker, arena, probe, rsp);
        }
        if (!is_aligned || probe->hits >= checker->max_good_hits) {
            MiRecord answer;
            (void)gdb_session_command(session, arena,
                                      str_format(arena, "-break-disable %.*s",
                                                 STR_PRINT(probe->breakpoint)),
                                      30.0, &answer, &ignored);
        }
    }
}

Str gdb_violation_text(Arena *arena, const GdbViolation *violation) {
    Str message = violation->kind == GDB_PROBE_ENTRY
                      ? str_format(arena, "%.*s entrou com RSP %llu mod 16 (esperado 8)",
                                   STR_PRINT(violation->function),
                                   (unsigned long long)(violation->rsp % 16))
                      : str_format(arena, "call para %.*s com RSP %llu mod 16 (esperado 0)",
                                   STR_PRINT(violation->target),
                                   (unsigned long long)(violation->rsp % 16));
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text, "%.*s:%d: alinhamento em runtime: %.*s",
                              STR_PRINT(violation->file), violation->line, STR_PRINT(message));
    if (violation->chain.count > 0) {
        str_builder_append(&text, STR_LIT("\n    pilha: "));
        for (size_t i = 0; i < violation->chain.count; i++) {
            if (i > 0) {
                str_builder_append(&text, STR_LIT(" <- "));
            }
            str_builder_append(&text, *(Str *)vec_at(&violation->chain, i));
        }
    }
    return str_builder_result(&text);
}

Str gdb_align_report(Arena *arena, const GdbAlignmentChecker *checker) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < checker->violations.count; i++) {
        str_builder_append(&text, gdb_violation_text(arena, vec_at(&checker->violations, i)));
        str_builder_append_char(&text, '\n');
    }
    str_builder_append_format(&text, "verificador de alinhamento: %zu pontos, ate %d passagens "
                                     "corretas por ponto, %d passagens observadas, %zu "
                                     "violacao(oes)\n",
                              checker->probes.count, checker->max_good_hits, checker->hits,
                              checker->violations.count);
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ typed watchpoints */

static bool has_float_data(const NasmOperation *op) {
    for (size_t i = 0; i < op->item_count; i++) {
        if (op->items[i].kind == NASM_ITEM_FLOAT) {
            return true;
        }
    }
    return false;
}

bool gdb_watch_symbol(GdbSession *session, Arena *arena, Str name, Str field, Str kind,
                      Str *number, Str *expression, Error *error) {
    if (session->tables == nullptr) {
        error_set(error, "watchpoint tipado precisa do asmdbg.toml do projeto");
        return false;
    }
    uint64_t address;
    if (!gdb_session_symbol_address(session, arena, name, &address)) {
        error_set(error, "simbolo %.*s nao encontrado no executavel", STR_PRINT(name));
        return false;
    }
    int64_t size = 0;
    int64_t offset = 0;
    bool is_float = false;
    for (size_t t = 0; t < session->table_count; t++) {
        const NasmSymbolTable *table = &session->tables[t];
        const NasmSymbol *symbol = map_get(&table->symbols, name);
        if (symbol == nullptr || symbol->kind != NASM_SYMBOL_LABEL) {
            continue;
        }
        size = symbol->has_size ? symbol->size : 0;
        const NasmStatement *statement = vec_at(&table->statements, symbol->statement);
        is_float = has_float_data(&statement->op);
        for (size_t s = 0; field.length > 0 && s < table->strucs.entries.count; s++) {
            const NasmStruc *struc = ((MapEntry *)vec_at(&table->strucs.entries, s))->value;
            bool found = false;
            for (size_t f = 0; f < struc->fields.count && !found; f++) {
                const NasmField *candidate = vec_at(&struc->fields, f);
                if (str_equal(candidate->name, field)) {
                    offset = candidate->offset;
                    size = candidate->size;
                    found = true;
                }
            }
            if (found) {
                break;
            }
        }
        break;
    }
    if (size <= 0) {
        size = 8;
    }
    size = size > 8 ? 8 : (size == 1 || size == 2 || size == 4 || size == 8) ? size : 4;
    const char *type = is_float && size == 4 ? "float"
                       : is_float && size == 8 ? "double"
                       : size == 1 ? "unsigned char"
                       : size == 2 ? "unsigned short"
                       : size == 4 ? "unsigned int" : "unsigned long long";
    *expression = str_format(arena, "*(%s*)0x%llx", type,
                             (unsigned long long)(address + (uint64_t)offset));
    return gdb_session_watch(session, arena, *expression, kind, number, error);
}
