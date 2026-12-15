/*
 * analysis/program.c — units, functions, targets and owners.
 */
#include "analysis/program.h"

#include "analysis/mnemonics.h"
#include "base/file.h"

/* ------------------------------------------------------------------ units */

static bool is_code_section(const NasmSymbolTable *table, Str name) {
    const NasmSection *section = map_get(&table->sections, name);
    return section != nullptr && section->has_code;
}

static void unit_init(ProgramUnit *unit, Arena *arena, size_t index,
                      const NasmSymbolTable *table) {
    size_t count = table->statements.count;
    unit->index = index;
    unit->table = table;
    vec_init(&unit->sections, arena, sizeof(ProgramSection));
    unit->places = arena_alloc(arena, count * sizeof(ProgramPlace) + 1);
    unit->owners = arena_alloc(arena, count * sizeof(Function *) + 1);
    unit->is_jump_target = arena_alloc(arena, count + 1);

    for (size_t i = 0; i < count; i++) {
        unit->places[i] = (ProgramPlace){ PROGRAM_NONE, PROGRAM_NONE };
        const NasmPlacement *placement = vec_at(&table->placement, i);
        const NasmStatement *statement = vec_at(&table->statements, i);
        bool is_code = statement->label != nullptr || statement->op.kind != NASM_OP_NONE;
        if (!is_code_section(table, placement->section) || !is_code
            || statement->op.kind == NASM_OP_EQU) {
            continue;
        }
        size_t s = 0;
        while (s < unit->sections.count
               && !str_equal(((ProgramSection *)vec_at(&unit->sections, s))->name,
                             placement->section)) {
            s += 1;
        }
        if (s == unit->sections.count) {
            ProgramSection *section = vec_push(&unit->sections);
            section->name = placement->section;
            vec_init(&section->statements, arena, sizeof(size_t));
        }
        ProgramSection *section = vec_at(&unit->sections, s);
        unit->places[i] = (ProgramPlace){ s, section->statements.count };
        *(size_t *)vec_push(&section->statements) = i;
    }
}

const ProgramUnit *program_unit(const Program *program, size_t unit) {
    return vec_at(&program->units, unit);
}

const NasmStatement *program_statement(const Program *program, size_t unit, size_t statement) {
    return vec_at(&program_unit(program, unit)->table->statements, statement);
}

const NasmOperation *program_instruction(const Program *program, size_t unit,
                                         size_t statement) {
    const NasmOperation *op = &program_statement(program, unit, statement)->op;
    return op->kind == NASM_OP_INSTRUCTION ? op : nullptr;
}

/* The statements of the section of `statement` (which must be in one). */
static const Vec *section_of(const ProgramUnit *unit, size_t statement) {
    const ProgramSection *section = vec_at(&unit->sections, unit->places[statement].section);
    return &section->statements;
}

static bool is_data(NasmOpKind kind) {
    return kind == NASM_OP_DATA || kind == NASM_OP_RESERVE || kind == NASM_OP_INCBIN;
}

size_t program_first_instruction_from(const Program *program, size_t unit, size_t statement) {
    const ProgramUnit *view = program_unit(program, unit);
    if (view->places[statement].section == PROGRAM_NONE) {
        return PROGRAM_NONE;
    }
    const Vec *order = section_of(view, statement);
    for (size_t k = view->places[statement].position; k < order->count; k++) {
        size_t j = *(size_t *)vec_at(order, k);
        NasmOpKind kind = program_statement(program, unit, j)->op.kind;
        if (kind == NASM_OP_INSTRUCTION) {
            return j;
        }
        if (is_data(kind)) {
            return PROGRAM_NONE;
        }
    }
    return PROGRAM_NONE;
}

size_t program_next_instruction(const Program *program, size_t unit, size_t statement) {
    const ProgramUnit *view = program_unit(program, unit);
    const Vec *order = section_of(view, statement);
    size_t k = view->places[statement].position + 1;
    if (k >= order->count) {
        return PROGRAM_NONE;
    }
    return program_first_instruction_from(program, unit, *(size_t *)vec_at(order, k));
}

size_t program_previous_instruction(const Program *program, size_t unit, size_t statement) {
    const ProgramUnit *view = program_unit(program, unit);
    const Vec *order = section_of(view, statement);
    for (size_t k = view->places[statement].position; k-- > 0;) {
        size_t j = *(size_t *)vec_at(order, k);
        NasmOpKind kind = program_statement(program, unit, j)->op.kind;
        if (kind == NASM_OP_INSTRUCTION) {
            return j;
        }
        if (is_data(kind)) {
            return PROGRAM_NONE;
        }
    }
    return PROGRAM_NONE;
}

size_t program_code_label(const Program *program, size_t unit, Str name) {
    const NasmSymbolTable *table = program_unit(program, unit)->table;
    const NasmSymbol *symbol = map_get(&table->symbols, name);
    if (symbol == nullptr || symbol->kind != NASM_SYMBOL_LABEL
        || !is_code_section(table, symbol->section)) {
        return PROGRAM_NONE;
    }
    return symbol->statement;
}

/* ------------------------------------------------------------------ names */

static bool defines(const NasmSymbolTable *table, Str name) {
    const NasmSymbol *symbol = map_get(&table->symbols, name);
    return symbol != nullptr && symbol->kind != NASM_SYMBOL_EXTERN
           && symbol->kind != NASM_SYMBOL_COMMON;
}

size_t program_defined_in(const Program *program, size_t unit, Str name) {
    if (defines(program_unit(program, unit)->table, name)) {
        return unit;
    }
    const size_t *exporter = map_get(&program->global_definitions, name);
    return exporter != nullptr ? *exporter : PROGRAM_NONE;
}

bool program_is_internal(const Program *program, Str name) {
    if (map_get(&program->global_definitions, name) != nullptr) {
        return true;
    }
    for (size_t u = 0; u < program->units.count; u++) {
        if (defines(program_unit(program, u)->table, name)) {
            return true;
        }
    }
    return false;
}

bool program_constant(const Program *program, size_t unit, const NasmExpr *expr,
                      int64_t *value) {
    if (expr == nullptr || expr->root == nullptr) {
        return false;
    }
    NasmEvalContext context = {
        .lookup = nasm_symbol_lookup,
        .context = (void *)program_unit(program, unit)->table,
    };
    NasmValue result;
    Error error;
    if (nasm_expr_evaluate(expr->root, &context, &result, &error) != NASM_EVAL_OK
        || result.is_address) {
        return false;
    }
    *value = result.number;
    return true;
}

Str program_branch_symbol(const NasmOperation *instruction) {
    if (instruction->operand_count == 0) {
        return (Str){ 0 };
    }
    const NasmOperand *operand = &instruction->operands[0];
    if (operand->kind == NASM_OPERAND_IMMEDIATE && operand->expr.root != nullptr
        && operand->expr.root->kind == NASM_NODE_SYMBOL) {
        return operand->expr.root->text;
    }
    return (Str){ 0 };
}

/* ------------------------------------------------------------------ functions */

static Str function_key(Arena *arena, size_t unit, Str name) {
    return str_format(arena, "%zu:%.*s", unit, STR_PRINT(name));
}

const Function *program_function(const Program *program, size_t unit, Str name) {
    return map_get(&program->function_index, function_key(program->arena, unit, name));
}

/* Records `reason` for the function at the label `name` of `unit`, creating it the first
   time: the order of creation is the order of program->functions. */
static void add_reason(Program *program, size_t unit, Str name, FunctionReason reason) {
    Str key = function_key(program->arena, unit, name);
    Function *function = map_get(&program->function_index, key);
    if (function == nullptr) {
        function = arena_alloc(program->arena, sizeof(Function));
        function->index = program->functions.count;
        function->unit = unit;
        function->name = name;
        map_put(&program->function_index, key, function);
        *(Function **)vec_push(&program->functions) = function;
    }
    function->reasons |= reason;
}

/* Called and global labels of every unit. A jump does not make a function. */
static void find_called_and_global(Program *program) {
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                const NasmOperation *op = program_instruction(program, u,
                                                              *(size_t *)vec_at(order, k));
                Str name = op != nullptr ? program_branch_symbol(op) : (Str){ 0 };
                if (name.length == 0 || !str_equal(op->word, STR_LIT("call"))) {
                    continue;
                }
                size_t defining = program_defined_in(program, u, name);
                if (defining != PROGRAM_NONE
                    && program_code_label(program, defining, name) != PROGRAM_NONE) {
                    add_reason(program, defining, name, FUNCTION_CALLED);
                }
            }
        }
        const Map *globals = &view->table->globals;
        for (size_t g = 0; g < globals->entries.count; g++) {
            Str name = ((MapEntry *)vec_at(&globals->entries, g))->key;
            if (program_code_label(program, u, name) != PROGRAM_NONE) {
                add_reason(program, u, name, FUNCTION_GLOBAL);
            }
        }
    }
}

/* The entry points are looked up from the first unit; one no unit exports is taken from the
   first unit that has it as a code label. */
static void find_entry_points(Program *program) {
    const Vec *entry_points = &program->project->entry_points;
    for (size_t e = 0; e < entry_points->count && program->units.count > 0; e++) {
        Str name = *(Str *)vec_at(entry_points, e);
        size_t defining = program_defined_in(program, 0, name);
        for (size_t u = 0; defining == PROGRAM_NONE && u < program->units.count; u++) {
            if (program_code_label(program, u, name) != PROGRAM_NONE) {
                defining = u;
            }
        }
        if (defining != PROGRAM_NONE
            && program_code_label(program, defining, name) != PROGRAM_NONE) {
            add_reason(program, defining, name, FUNCTION_ENTRY);
        }
    }
}

/* Whether a jmp or jcc among `order[from..to)` goes to `name`. */
static bool jumps_to(const Program *program, size_t unit, const Vec *order, size_t from,
                     size_t to, Str name) {
    for (size_t k = from; k < to; k++) {
        const NasmOperation *op = program_instruction(program, unit, *(size_t *)vec_at(order, k));
        if (op != nullptr && !str_equal(op->word, STR_LIT("call"))
            && str_equal(program_branch_symbol(op), name)) {
            return true;
        }
    }
    return false;
}

/* A label nothing falls into and the function before it does not jump to (jumps from other
   functions do not count) starts a function of its own. */
static void find_orphans(Program *program) {
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            size_t function_start = 0;      /* position of the previous function's label */
            for (size_t k = 0; k < order->count; k++) {
                size_t i = *(size_t *)vec_at(order, k);
                const NasmLabel *label = program_statement(program, u, i)->label;
                if (label == nullptr || label->is_local || label->is_special) {
                    continue;
                }
                const NasmSymbol *symbol = map_get(&view->table->symbols, label->name);
                if (symbol == nullptr || symbol->statement != i) {
                    continue;
                }
                if (program_function(program, u, label->name) != nullptr) {
                    function_start = k;
                    continue;
                }
                size_t previous = program_previous_instruction(program, u, i);
                if (previous != PROGRAM_NONE
                    && mnemonic_falls_through(program_instruction(program, u, previous)->word)) {
                    continue;
                }
                if (!jumps_to(program, u, order, function_start, k, label->name)) {
                    add_reason(program, u, label->name, FUNCTION_ORPHAN);
                    function_start = k;
                }
            }
        }
    }
}

/* The owner of each statement: the last function start at or before it in its section. */
static void find_owners(Program *program, ProgramUnit *unit) {
    size_t count = unit->table->statements.count;
    const Function **starts = arena_alloc(program->arena, count * sizeof(Function *) + 1);
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->unit == unit->index) {
            starts[function->label] = function;
        }
    }
    for (size_t s = 0; s < unit->sections.count; s++) {
        const Vec *order = &((ProgramSection *)vec_at(&unit->sections, s))->statements;
        const Function *owner = nullptr;
        for (size_t k = 0; k < order->count; k++) {
            size_t i = *(size_t *)vec_at(order, k);
            if (starts[i] != nullptr) {
                owner = starts[i];
            }
            unit->owners[i] = owner;
        }
    }
}

static void find_jump_targets(Program *program, ProgramUnit *unit) {
    for (size_t s = 0; s < unit->sections.count; s++) {
        const Vec *order = &((ProgramSection *)vec_at(&unit->sections, s))->statements;
        for (size_t k = 0; k < order->count; k++) {
            const NasmOperation *op = program_instruction(program, unit->index,
                                                          *(size_t *)vec_at(order, k));
            if (op == nullptr || (!str_equal(op->word, STR_LIT("jmp"))
                                  && !mnemonic_is_conditional_jump(op->word))) {
                continue;
            }
            Target target = program_target(program, unit->index, op);
            if (target.unit == unit->index && target.statement != PROGRAM_NONE) {
                unit->is_jump_target[target.statement] = true;
            }
        }
    }
}

/* ------------------------------------------------------------------ building */

void program_init(Program *program, Arena *arena, const Project *project, const Vec *tables) {
    program->arena = arena;
    program->project = project;
    vec_init(&program->units, arena, sizeof(ProgramUnit));
    map_init(&program->global_definitions, arena);
    vec_init(&program->functions, arena, sizeof(Function *));
    map_init(&program->function_index, arena);

    for (size_t u = 0; u < tables->count; u++) {
        unit_init(vec_push(&program->units), arena, u, vec_at(tables, u));
    }
    for (size_t u = 0; u < tables->count; u++) {
        const NasmSymbolTable *table = program_unit(program, u)->table;
        for (size_t g = 0; g < table->globals.entries.count; g++) {
            Str name = ((MapEntry *)vec_at(&table->globals.entries, g))->key;
            if (defines(table, name) && map_get(&program->global_definitions, name) == nullptr) {
                size_t *unit = arena_alloc(arena, sizeof(size_t));
                *unit = u;
                map_put(&program->global_definitions, name, unit);
            }
        }
    }

    find_called_and_global(program);
    find_entry_points(program);
    find_orphans(program);
    for (size_t f = 0; f < program->functions.count; f++) {
        Function *function = *(Function **)vec_at(&program->functions, f);
        function->label = program_code_label(program, function->unit, function->name);
        function->entry = program_first_instruction_from(program, function->unit,
                                                         function->label);
        function->site = program_site(program, function->unit, function->label);
    }
    for (size_t u = 0; u < program->units.count; u++) {
        ProgramUnit *unit = vec_at(&program->units, u);
        find_owners(program, unit);
        find_jump_targets(program, unit);
    }
}

bool program_load(Program *program, Arena *arena, const Project *project, Str toolchain_nasm,
                  Error *error) {
    NasmProjectSources sources = project_sources(project, toolchain_nasm);
    Vec units;
    if (!nasm_load_units(arena, &sources, &units, error)) {
        return false;
    }
    Vec tables;
    vec_init(&tables, arena, sizeof(NasmSymbolTable));
    for (size_t u = 0; u < units.count; u++) {
        if (!nasm_load_unit(arena, vec_at(&units, u), vec_push(&tables), error)) {
            return false;
        }
    }
    program_init(program, arena, project, &tables);
    return true;
}

/* ------------------------------------------------------------------ questions */

Target program_target(const Program *program, size_t unit, const NasmOperation *instruction) {
    Target target = { .kind = TARGET_INDIRECT, .unit = PROGRAM_NONE,
                      .statement = PROGRAM_NONE };
    target.name = program_branch_symbol(instruction);
    if (target.name.length == 0) {
        return target;
    }
    target.kind = TARGET_EXTERNAL;
    size_t defining = program_defined_in(program, unit, target.name);
    if (defining == PROGRAM_NONE) {
        return target;
    }
    size_t label = program_code_label(program, defining, target.name);
    if (label == PROGRAM_NONE) {
        return target;      /* a data symbol that is called: treated as external */
    }
    target.unit = defining;
    target.function = program_function(program, defining, target.name);
    if (target.function != nullptr) {
        target.kind = TARGET_FUNCTION;
        target.statement = target.function->entry;
    } else {
        target.kind = TARGET_LABEL;
        target.statement = program_first_instruction_from(program, defining, label);
    }
    return target;
}

const Function *program_owner(const Program *program, size_t unit, size_t statement) {
    return program_unit(program, unit)->owners[statement];
}

NasmPosition program_site(const Program *program, size_t unit, size_t statement) {
    return program_statement(program, unit, statement)->line->site;
}

FindingLocation program_location(const Program *program, NasmPosition site) {
    Str relative = file_relative_path(program->arena, site.file, program->project->root);
    char *text = arena_alloc(program->arena, relative.length + 1);
    for (size_t i = 0; i < relative.length; i++) {
        text[i] = relative.data[i] == '\\' ? '/' : relative.data[i];
    }
    return (FindingLocation){ .file = { text, relative.length }, .line = site.line };
}

Finding *program_finding(const Program *program, const char *rule, size_t unit,
                         size_t statement, Str message, const Function *fallback) {
    const Function *owner = program_owner(program, unit, statement);
    if (owner == nullptr) {
        owner = fallback;
    }
    FindingLocation place = program_location(program, program_site(program, unit, statement));
    return finding_new(program->arena, rule, place, message,
                       owner != nullptr ? owner->name : (Str){ 0 });
}
