/*
 * analysis/loop_graph.c — builds the graph: nodes and where they lead, then the variables
 * and which of them can be tracked, then what each called function may run.
 */
#include "analysis/loop_graph.h"

#include "analysis/access.h"
#include "analysis/cfg.h"
#include "analysis/mnemonics.h"
#include "base/file.h"
#include "base/map.h"
#include "nasm/eval.h"
#include "nasm/symbols.h"

/* Leave the flags as they were. */
static const char *const KEEPS_FLAGS[] = {
    "mov", "movzx", "movsx", "movsxd", "lea", "push", "pop", "xchg", "not", "bswap", "cbw",
    "cwd", "cwde", "cdq", "cdqe", "cqo", "nop", "movss", "movaps", "movups", "movd", "movq",
    "movdqa", "movdqu", "lodsb", "lodsw", "lodsd", "stosb", "stosw", "stosd", "movsb", "movsw",
    "movsd", "jmp", nullptr,
};

/* Names a program's first function has when the settings do not say. */
static const char *const START_NAMES[] = { "_start", "start", "_main", "WinMain", nullptr };

typedef struct {
    LoopGraph *graph;
    const Program *program;
    Arena *arena;
    uint32_t **node_of;         /* [unit][statement]: its node + 1, or 0 */
    Map variable_index;         /* "unit:offset:symbol" -> index + 1 */
    Map escaped;                /* "unit:symbol": its address is taken */
    Vec c_texts;                /* Str: the C sources of the project */
} Builder;

const LoopVariable *loop_graph_variable(const LoopGraph *graph, uint32_t variable) {
    return vec_at(&graph->variables, variable);
}

bool loop_graph_body_has(const LoopBody *body, uint32_t node) {
    return (body->nodes[node / 64] >> (node % 64) & 1) != 0;
}

static uint32_t node_at(const Builder *builder, size_t unit, size_t statement) {
    return unit == PROGRAM_NONE || statement == PROGRAM_NONE
               ? LOOP_NONE
               : builder->node_of[unit][statement] - 1;     /* 0 - 1 is LOOP_NONE */
}

/* ------------------------------------------------------------------ nodes */

/* Whether a syscall or int at `statement` ends the program: the function number is looked
   for in the few instructions before it. */
static bool ends_program(const Program *program, size_t unit, size_t statement) {
    const NasmOperation *instruction = program_instruction(program, unit, statement);
    bool is_syscall = str_equal(instruction->word, STR_LIT("syscall"));
    int64_t interrupt = 0;
    if (!is_syscall
        && (!str_equal(instruction->word, STR_LIT("int")) || instruction->operand_count != 1
            || !program_constant(program, unit, &instruction->operands[0].expr, &interrupt))) {
        return false;
    }
    if (interrupt == 0x20) {
        return true;
    }
    for (int back = 0; back < 5; back++) {
        statement = program_previous_instruction(program, unit, statement);
        if (statement == PROGRAM_NONE) {
            return false;
        }
        const NasmOperation *before = program_instruction(program, unit, statement);
        int64_t number;
        if (!str_equal(before->word, STR_LIT("mov")) || before->operand_count != 2
            || effects_operand_family(&before->operands[0]) != REG_RAX) {
            continue;
        }
        if (before->operands[1].kind != NASM_OPERAND_IMMEDIATE
            || !program_constant(program, unit, &before->operands[1].expr, &number)) {
            return false;
        }
        if (is_syscall) {               /* Linux exit and exit_group; macOS exit */
            return number == 60 || number == 231 || number == 0x2000001;
        }
        if (interrupt == 0x80) {
            return number == 1 || number == 252;
        }
        int64_t dos_function = before->operands[0].reg.is_high ? number : number >> 8 & 0xff;
        return interrupt == 0x21
               && (dos_function == 0x4c || dos_function == 0 || dos_function == 0x31);
    }
    return false;
}

static void connect_node(const Builder *builder, LoopNode *node) {
    const Program *program = builder->program;
    const NasmOperation *instruction = node->instruction;
    Str mnemonic = instruction->word;
    bool is_call = str_equal(mnemonic, STR_LIT("call"));
    bool is_jump = str_equal(mnemonic, STR_LIT("jmp"));
    node->next = LOOP_NONE;
    node->jump = LOOP_NONE;
    node->call = LOOP_NONE;
    node->is_conditional = mnemonic_is_conditional_jump(mnemonic);
    node->keeps_flags = mnemonic_in(mnemonic, KEEPS_FLAGS) || node->is_conditional;
    node->returns = mnemonic_is_return(mnemonic);
    if (!cfg_is_terminator(program, node->unit, instruction)
        && !ends_program(program, node->unit, node->statement)) {
        node->next = node_at(builder, node->unit,
                             program_next_instruction(program, node->unit, node->statement));
    }
    if (is_call || is_jump || node->is_conditional) {
        Target target = program_target(program, node->unit, instruction);
        uint32_t to = node_at(builder, target.unit, target.statement);
        *(is_call ? &node->call : &node->jump) = to;
        node->returns |= is_jump && target.kind == TARGET_EXTERNAL;
    }
}

/* ------------------------------------------------------------------ variables */

static Str symbol_key(Arena *arena, size_t unit, Str symbol) {
    return str_format(arena, "%zu:%.*s", unit, STR_PRINT(symbol));
}

static const NasmSymbol *data_symbol(const Program *program, size_t unit, Str name,
                                     size_t *defining) {
    *defining = program_defined_in(program, unit, name);
    if (*defining == PROGRAM_NONE) {
        return nullptr;
    }
    const NasmSymbol *symbol = map_get(&program_unit(program, *defining)->table->symbols, name);
    return symbol != nullptr && nasm_symbol_is_data(symbol) ? symbol : nullptr;
}

/* The address of every data symbol in the expression is taken. */
static void escape_symbols(Builder *builder, size_t unit, const NasmExpr *expr) {
    if (expr == nullptr || expr->root == nullptr) {
        return;
    }
    Vec names = nasm_node_symbols(builder->arena, expr->root);
    for (size_t i = 0; i < names.count; i++) {
        size_t defining;
        const NasmSymbol *symbol = data_symbol(builder->program, unit, *(Str *)vec_at(&names, i),
                                               &defining);
        if (symbol != nullptr) {
            map_put(&builder->escaped, symbol_key(builder->arena, defining, symbol->name),
                    builder);
        }
    }
}

/* What an address expression is made of: the lookup counts the data symbols and gives them
   all the address 0, so that the value of the expression is the offset from the symbol. */
typedef struct {
    const Program *program;
    size_t unit;
    const NasmSymbol *symbol;   /* the last one found */
    size_t defining;
    int found;
} AddressParts;

static bool look_up_part(void *context, Str name, NasmValue *value) {
    AddressParts *parts = context;
    size_t defining;
    const NasmSymbol *symbol = data_symbol(parts->program, parts->unit, name, &defining);
    if (symbol == nullptr) {
        return nasm_symbol_lookup((void *)program_unit(parts->program, parts->unit)->table, name,
                                  value);
    }
    parts->symbol = symbol;
    parts->defining = defining;
    parts->found += 1;
    *value = nasm_value_address(STR_LIT("@"), 0);
    return true;
}

/* The value the variable has when the program starts: 0 for reserved memory, or the first
   item of its data. */
static void find_initial(const Program *program, LoopVariable *variable, size_t statement) {
    const Vec *statements = &program_unit(program, variable->unit)->table->statements;
    while (statement < statements->count) {
        const NasmOperation *op = &((const NasmStatement *)vec_at(statements, statement))->op;
        if (op->kind == NASM_OP_RESERVE) {
            variable->has_initial = true;
            variable->initial_bits = 64;
            return;
        }
        if (op->kind != NASM_OP_NONE) {
            variable->has_initial = op->kind == NASM_OP_DATA && variable->offset == 0
                                    && op->times == nullptr
                                    && op->items[0].kind == NASM_ITEM_EXPR
                                    && program_constant(program, variable->unit,
                                                        &op->items[0].expr, &variable->initial);
            variable->initial_bits = op->unit * 8;
            return;
        }
        statement += 1;
    }
}

/* The variable a memory operand names, or LOOP_NONE when it is not a fixed place. */
static uint32_t variable_of(Builder *builder, size_t unit, const NasmOperand *operand) {
    const NasmExpr *displacement = operand->memory.displacement;
    if (operand->memory.base != nullptr || operand->memory.index != nullptr
        || displacement == nullptr || displacement->root == nullptr) {
        return LOOP_NONE;
    }
    AddressParts parts = { .program = builder->program, .unit = unit };
    NasmEvalContext context = { .lookup = look_up_part, .context = &parts };
    NasmValue value;
    Error error;
    if (nasm_expr_evaluate(displacement->root, &context, &value, &error) != NASM_EVAL_OK
        || parts.found != 1 || !value.is_address) {
        return LOOP_NONE;
    }
    Str key = str_format(builder->arena, "%zu:%lld:%.*s", parts.defining,
                         (long long)value.number, STR_PRINT(parts.symbol->name));
    uintptr_t known = (uintptr_t)map_get(&builder->variable_index, key);
    if (known != 0) {
        return (uint32_t)known - 1;
    }
    LoopVariable *variable = vec_push(&builder->graph->variables);
    variable->unit = parts.defining;
    variable->symbol = parts.symbol->name;
    variable->offset = value.number;
    find_initial(builder->program, variable, parts.symbol->statement);
    size_t count = builder->graph->variables.count;
    map_put(&builder->variable_index, key, (void *)(uintptr_t)count);
    return (uint32_t)count - 1;
}

/* Whether writing the memory operand ignores what was there. */
static bool is_plain_store(Str mnemonic) {
    return str_starts_with(mnemonic, STR_LIT("mov")) || str_starts_with(mnemonic, STR_LIT("set"))
           || str_starts_with(mnemonic, STR_LIT("vmov")) || str_equal(mnemonic, STR_LIT("pop"));
}

static void read_operands(Builder *builder, LoopNode *node) {
    const NasmOperation *instruction = node->instruction;
    bool is_branch = str_equal(instruction->word, STR_LIT("call"))
                     || str_equal(instruction->word, STR_LIT("jmp")) || node->is_conditional;
    node->variable = LOOP_NONE;
    for (size_t i = 0; i < instruction->operand_count; i++) {
        const NasmOperand *operand = &instruction->operands[i];
        if (operand->kind == NASM_OPERAND_IMMEDIATE && !is_branch) {
            node->has_constant = program_constant(builder->program, node->unit, &operand->expr,
                                                  &node->constant);
            escape_symbols(builder, node->unit, &operand->expr);
        }
        if (operand->kind != NASM_OPERAND_MEMORY) {
            continue;
        }
        bool is_lea = str_equal(instruction->word, STR_LIT("lea"));
        uint32_t variable = is_lea ? LOOP_NONE : variable_of(builder, node->unit, operand);
        if (variable == LOOP_NONE) {
            escape_symbols(builder, node->unit, operand->memory.displacement);
            continue;
        }
        node->variable = variable;
        node->writes = access_writes_memory(instruction, i);
        node->reads = !node->writes || !is_plain_store(instruction->word);
        int bytes = operand->size > 0 ? operand->size : access_width(instruction, operand);
        node->access_bits = bytes * 8;
        LoopVariable *accessed = vec_at(&builder->graph->variables, variable);
        accessed->is_written |= node->writes;
        accessed->bits = node->access_bits > accessed->bits ? node->access_bits : accessed->bits;
    }
}

static void escape_data_pointers(Builder *builder) {
    for (size_t u = 0; u < builder->program->units.count; u++) {
        const Vec *statements = &program_unit(builder->program, u)->table->statements;
        for (size_t i = 0; i < statements->count; i++) {
            const NasmOperation *op = &((const NasmStatement *)vec_at(statements, i))->op;
            for (size_t k = 0; op->kind == NASM_OP_DATA && k < op->item_count; k++) {
                if (op->items[k].kind == NASM_ITEM_EXPR) {
                    escape_symbols(builder, u, &op->items[k].expr);
                }
            }
        }
    }
}

/* Whether the C sources of the project have the word `name`: they may write it. */
static bool is_in_c_sources(const Builder *builder, Str name) {
    for (size_t t = 0; t < builder->c_texts.count; t++) {
        Str text = *(Str *)vec_at(&builder->c_texts, t);
        size_t at;
        while (str_find(text, name, &at)) {
            if (str_is_word_boundary(text, at) && str_is_word_boundary(text, at + name.length)) {
                return true;
            }
            text = str_slice(text, at + name.length, text.length);
        }
    }
    return false;
}

static void read_c_sources(Builder *builder) {
    vec_init(&builder->c_texts, builder->arena, sizeof(Str));
    const Vec *paths = &builder->program->project->c_sources;
    for (size_t i = 0; i < paths->count; i++) {
        Str text;
        Error error;
        /* a source that cannot be read is reported by the C rules, not here */
        if (file_read_all(builder->arena, *(Str *)vec_at(paths, i), &text, &error)) {
            *(Str *)vec_push(&builder->c_texts) = text;
        }
    }
}

static bool overlaps_another(const LoopGraph *graph, const LoopVariable *variable) {
    for (size_t i = 0; i < graph->variables.count; i++) {
        const LoopVariable *other = vec_at(&graph->variables, i);
        if (other != variable && other->unit == variable->unit
            && str_equal(other->symbol, variable->symbol)
            && other->offset < variable->offset + variable->bits / 8
            && variable->offset < other->offset + other->bits / 8) {
            return true;
        }
    }
    return false;
}

static void choose_tracked(Builder *builder) {
    LoopGraph *graph = builder->graph;
    escape_data_pointers(builder);
    read_c_sources(builder);
    for (size_t i = 0; i < graph->variables.count; i++) {
        LoopVariable *variable = vec_at(&graph->variables, i);
        const Map *globals = &program_unit(builder->program, variable->unit)->table->globals;
        bool is_escaped = map_get(&builder->escaped, symbol_key(builder->arena, variable->unit,
                                                                variable->symbol)) != nullptr;
        bool is_shared_with_c = map_get(globals, variable->symbol) != nullptr
                                && is_in_c_sources(builder, variable->symbol);
        variable->is_tracked = !is_escaped && !is_shared_with_c
                               && !overlaps_another(graph, variable);
    }
}

/* ------------------------------------------------------------------ entry and bodies */

static uint32_t function_entry(const Builder *builder, const Function *function) {
    return function != nullptr ? node_at(builder, function->unit, function->entry) : LOOP_NONE;
}

static uint32_t find_entry(const Builder *builder) {
    const Program *program = builder->program;
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if ((function->reasons & FUNCTION_ENTRY) != 0
            && function_entry(builder, function) != LOOP_NONE) {
            return function_entry(builder, function);
        }
    }
    if (program->project->target == PROJECT_DOS_COM) {
        return builder->graph->node_count > 0 ? 0 : LOOP_NONE;      /* the image starts there */
    }
    for (size_t u = 0; u < program->units.count; u++) {
        if (program->project->target == PROJECT_DOS_EXE) {
            size_t start = program_code_label(program, u, STR_LIT("..start"));
            if (start != PROGRAM_NONE) {
                return node_at(builder, u, program_first_instruction_from(program, u, start));
            }
        }
        for (size_t n = 0; START_NAMES[n] != nullptr; n++) {
            const Function *function = program_function(program, u, str_from_cstr(START_NAMES[n]));
            if (function_entry(builder, function) != LOOP_NONE) {
                return function_entry(builder, function);
            }
        }
    }
    return LOOP_NONE;
}

static LoopBody make_body(const LoopGraph *graph, Arena *arena, uint32_t entry) {
    static const int VOLATILE[] = { REG_RAX, REG_RCX, REG_RDX, REG_RSI, REG_RDI, REG_R8, REG_R9,
                                    REG_R10, REG_R11 };
    uint64_t *seen = arena_alloc(arena, (graph->node_count / 64 + 1) * sizeof(uint64_t));
    LoopBody body = { .entry = entry, .nodes = seen };
    Vec work;                   /* uint32_t */
    vec_init(&work, arena, sizeof(uint32_t));
    *(uint32_t *)vec_push(&work) = entry;
    seen[entry / 64] |= (uint64_t)1 << (entry % 64);
    for (size_t w = 0; w < work.count; w++) {
        const LoopNode *node = &graph->nodes[*(uint32_t *)vec_at(&work, w)];
        for (int i = 0; i < node->effects.write_count; i++) {
            body.clobbered |= regset_of(node->effects.writes[i]);
        }
        bool is_outside_call = str_equal(node->instruction->word, STR_LIT("call"))
                               && node->call == LOOP_NONE;
        for (size_t v = 0; is_outside_call && v < sizeof VOLATILE / sizeof VOLATILE[0]; v++) {
            body.clobbered |= regset_of(VOLATILE[v]);
        }
        const uint32_t follow[] = { node->next, node->jump, node->call };
        for (int i = 0; i < 3; i++) {
            uint32_t to = follow[i];
            if (to != LOOP_NONE && !loop_graph_body_has(&body, to)) {
                seen[to / 64] |= (uint64_t)1 << (to % 64);
                *(uint32_t *)vec_push(&work) = to;
            }
        }
    }
    return body;
}

static void add_body(LoopGraph *graph, Arena *arena, uint32_t entry) {
    if (graph->body_of[entry] == LOOP_NONE) {
        graph->body_of[entry] = (uint32_t)graph->bodies.count;
        *(LoopBody *)vec_push(&graph->bodies) = make_body(graph, arena, entry);
    }
}

/* Variables written by code the walk from the entry point does not run, or that also runs
   when something outside calls back a function whose address was taken. */
static void untrack_hidden_writes(Builder *builder) {
    LoopGraph *graph = builder->graph;
    bool **taken = cfg_address_taken(builder->program);
    Vec called_back;            /* LoopBody */
    vec_init(&called_back, builder->arena, sizeof(LoopBody));
    for (uint32_t n = 0; n < graph->node_count; n++) {
        if (taken[graph->nodes[n].unit][graph->nodes[n].statement]) {
            *(LoopBody *)vec_push(&called_back) = make_body(graph, builder->arena, n);
        }
    }
    const LoopBody *main_body = vec_at(&graph->bodies, graph->body_of[graph->entry]);
    for (uint32_t n = 0; n < graph->node_count; n++) {
        if (!graph->nodes[n].writes) {
            continue;
        }
        bool is_hidden = !loop_graph_body_has(main_body, n);
        for (size_t b = 0; !is_hidden && b < called_back.count; b++) {
            is_hidden = loop_graph_body_has(vec_at(&called_back, b), n);
        }
        if (is_hidden) {
            ((LoopVariable *)vec_at(&graph->variables, graph->nodes[n].variable))->is_tracked =
                false;
        }
    }
}

/* ------------------------------------------------------------------ building */

static void number_nodes(Builder *builder) {
    const Program *program = builder->program;
    LoopGraph *graph = builder->graph;
    Vec nodes;                  /* LoopNode */
    vec_init(&nodes, builder->arena, sizeof(LoopNode));
    builder->node_of = arena_alloc(builder->arena, program->units.count * sizeof(uint32_t *) + 1);
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *unit = program_unit(program, u);
        builder->node_of[u] = arena_alloc(builder->arena, (unit->table->statements.count + 1)
                                                              * sizeof(uint32_t));
        for (size_t s = 0; s < unit->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&unit->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                size_t statement = *(size_t *)vec_at(order, k);
                const NasmOperation *instruction = program_instruction(program, u, statement);
                if (instruction == nullptr) {
                    continue;
                }
                LoopNode *node = vec_push(&nodes);
                node->unit = u;
                node->statement = statement;
                node->instruction = instruction;
                node->owner = program_owner(program, u, statement);
                node->effects = effects_of(instruction);
                builder->node_of[u][statement] = (uint32_t)nodes.count;
            }
        }
    }
    graph->nodes = nodes.items;
    graph->node_count = (uint32_t)nodes.count;
}

void loop_graph_init(LoopGraph *graph, const Program *program) {
    Arena *arena = program->arena;
    *graph = (LoopGraph){ .program = program, .entry = LOOP_NONE };
    vec_init(&graph->variables, arena, sizeof(LoopVariable));
    vec_init(&graph->bodies, arena, sizeof(LoopBody));
    Builder builder = { .graph = graph, .program = program, .arena = arena };
    map_init(&builder.variable_index, arena);
    map_init(&builder.escaped, arena);

    number_nodes(&builder);
    graph->entry = find_entry(&builder);
    if (graph->entry == LOOP_NONE) {
        return;
    }
    for (uint32_t n = 0; n < graph->node_count; n++) {
        connect_node(&builder, &graph->nodes[n]);
        read_operands(&builder, &graph->nodes[n]);
    }
    choose_tracked(&builder);

    graph->body_of = arena_alloc(arena, graph->node_count * sizeof(uint32_t));
    for (uint32_t n = 0; n < graph->node_count; n++) {
        graph->body_of[n] = LOOP_NONE;
    }
    add_body(graph, arena, graph->entry);
    for (uint32_t n = 0; n < graph->node_count; n++) {
        if (graph->nodes[n].call != LOOP_NONE) {
            add_body(graph, arena, graph->nodes[n].call);
        }
    }
    untrack_hidden_writes(&builder);
}
