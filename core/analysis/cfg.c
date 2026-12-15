/*
 * analysis/cfg.c — reachability and the control flow rules.
 */
#include "analysis/cfg.h"

#include "analysis/mnemonics.h"

/* External functions that never return. */
static const char *const NO_RETURN[] = {
    "exit", "_exit", "_Exit", "abort", "quick_exit", "ExitProcess", "ExitThread", "longjmp",
    "_longjmp", "__stack_chk_fail", "__assert_fail", "_assert", "pthread_exit",
    "SDL_TriggerBreakpoint", nullptr,
};

/* What `align` emits: unreachable, but not a finding. */
static const char *const PADDING[] = { "nop", "int3", "ud2", nullptr };

typedef struct {
    size_t unit;
    size_t statement;
} Site;

bool cfg_is_terminator(const Program *program, size_t unit, const NasmOperation *instruction) {
    Str m = instruction->word;
    if (mnemonic_is_return(m) || mnemonic_is_stop(m) || str_equal(m, STR_LIT("jmp"))) {
        return true;
    }
    if (str_equal(m, STR_LIT("call"))) {
        Str name = program_branch_symbol(instruction);
        return name.length > 0 && mnemonic_in(name, NO_RETURN)
               && program_defined_in(program, unit, name) == PROGRAM_NONE;
    }
    return false;
}

static bool **unit_flags(const Program *program) {
    bool **flags = arena_alloc(program->arena, program->units.count * sizeof(bool *) + 1);
    for (size_t u = 0; u < program->units.count; u++) {
        flags[u] = arena_alloc(program->arena,
                               program_unit(program, u)->table->statements.count + 1);
    }
    return flags;
}

/* Marks the first instruction of each code label among `names` (Str). */
static void mark_code_labels(const Program *program, size_t unit, const Vec *names,
                             bool **taken) {
    for (size_t n = 0; n < names->count; n++) {
        Str name = *(Str *)vec_at(names, n);
        size_t defining = program_defined_in(program, unit, name);
        if (defining == PROGRAM_NONE) {
            continue;
        }
        size_t label = program_code_label(program, defining, name);
        if (label == PROGRAM_NONE) {
            continue;
        }
        size_t first = program_first_instruction_from(program, defining, label);
        if (first != PROGRAM_NONE) {
            taken[defining][first] = true;
        }
    }
}

bool **cfg_address_taken(const Program *program) {
    Arena *arena = program->arena;
    bool **taken = unit_flags(program);
    for (size_t u = 0; u < program->units.count; u++) {
        const Vec *statements = &program_unit(program, u)->table->statements;
        for (size_t i = 0; i < statements->count; i++) {
            const NasmOperation *op = &((const NasmStatement *)vec_at(statements, i))->op;
            if (op->kind == NASM_OP_DATA) {
                for (size_t k = 0; k < op->item_count; k++) {
                    if (op->items[k].kind == NASM_ITEM_EXPR) {
                        Vec names = nasm_node_symbols(arena, op->items[k].expr.root);
                        mark_code_labels(program, u, &names, taken);
                    }
                }
            } else if (op->kind == NASM_OP_INSTRUCTION) {
                bool is_direct = str_equal(op->word, STR_LIT("jmp"))
                                 || str_equal(op->word, STR_LIT("call"))
                                 || mnemonic_is_conditional_jump(op->word);
                for (size_t k = 0; k < op->operand_count; k++) {
                    const NasmOperand *operand = &op->operands[k];
                    const NasmNode *root = nullptr;
                    if (operand->kind == NASM_OPERAND_IMMEDIATE && !(is_direct && k == 0)) {
                        root = operand->expr.root;
                    } else if (operand->kind == NASM_OPERAND_MEMORY
                               && operand->memory.displacement != nullptr) {
                        root = operand->memory.displacement->root;
                    }
                    if (root != nullptr) {
                        Vec names = nasm_node_symbols(arena, root);
                        mark_code_labels(program, u, &names, taken);
                    }
                }
            }
        }
    }
    return taken;
}

bool **cfg_reachable(const Program *program) {
    Arena *arena = program->arena;
    bool **seen = unit_flags(program);
    Vec work;                   /* Site */
    vec_init(&work, arena, sizeof(Site));
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->entry != PROGRAM_NONE) {
            *(Site *)vec_push(&work) = (Site){ function->unit, function->entry };
        }
    }
    bool **taken = cfg_address_taken(program);
    for (size_t u = 0; u < program->units.count; u++) {
        size_t count = program_unit(program, u)->table->statements.count;
        for (size_t i = 0; i < count; i++) {
            if (taken[u][i]) {
                *(Site *)vec_push(&work) = (Site){ u, i };
            }
        }
    }
    for (size_t w = 0; w < work.count; w++) {
        Site site = *(Site *)vec_at(&work, w);
        if (seen[site.unit][site.statement]) {
            continue;
        }
        seen[site.unit][site.statement] = true;
        const NasmOperation *instruction = program_instruction(program, site.unit,
                                                               site.statement);
        if (!cfg_is_terminator(program, site.unit, instruction)) {
            size_t next = program_next_instruction(program, site.unit, site.statement);
            if (next != PROGRAM_NONE) {
                *(Site *)vec_push(&work) = (Site){ site.unit, next };
            }
        }
        Str m = instruction->word;
        if (str_equal(m, STR_LIT("jmp")) || str_equal(m, STR_LIT("call"))
            || mnemonic_is_conditional_jump(m)) {
            Target target = program_target(program, site.unit, instruction);
            if (target.statement != PROGRAM_NONE && target.unit != PROGRAM_NONE) {
                *(Site *)vec_push(&work) = (Site){ target.unit, target.statement };
            }
        }
    }
    return seen;
}

static void add(const Program *program, FindingList *findings, const char *rule, size_t unit,
                size_t statement, Str message, Str subject) {
    Finding *finding = program_finding(program, rule, unit, statement, message, nullptr);
    finding->subject = subject;
    finding_list_add(findings, finding);
}

/* The function whose first instruction is `statement`, or nullptr. */
static const Function *function_entered_at(const Program *program, size_t unit,
                                           size_t statement) {
    const Function *found = nullptr;
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->unit == unit && function->entry == statement) {
            found = function;   /* the last one wins, as in a dict built from the list */
        }
    }
    return found;
}

static void check_instruction(const Program *program, FindingList *findings, size_t unit,
                              Str section, size_t i, const NasmOperation *instruction) {
    Arena *arena = program->arena;
    Str m = instruction->word;
    size_t next = program_next_instruction(program, unit, i);
    bool is_terminator = cfg_is_terminator(program, unit, instruction);
    if (!is_terminator && next == PROGRAM_NONE) {
        Str message = str_format(arena, "depois de '%.*s' a execucao continua alem do fim do "
                                        "codigo da secao %.*s (fim do arquivo ou dados a "
                                        "seguir): falta ret ou jmp",
                                 STR_PRINT(m), STR_PRINT(section));
        add(program, findings, "CFG001", unit, i, message, (Str){ 0 });
    }
    if (!is_terminator && next != PROGRAM_NONE) {
        const Function *entered = function_entered_at(program, unit, next);
        const Function *current = program_owner(program, unit, i);
        if (entered != nullptr && current != nullptr && current != entered) {
            Str message = str_format(arena, "%.*s cai em %.*s sem ret/jmp: a execucao entra na "
                                            "funcao seguinte",
                                     STR_PRINT(current->name), STR_PRINT(entered->name));
            add(program, findings, "CFG002", unit, i, message, entered->name);
        }
    }
    if (str_equal(m, STR_LIT("jmp")) || mnemonic_is_conditional_jump(m)) {
        Target target = program_target(program, unit, instruction);
        if (target.unit == unit && target.statement != PROGRAM_NONE && target.statement == next) {
            Str message = str_format(arena, "%.*s %.*s salta para a instrucao seguinte: o salto "
                                            "nao tem efeito",
                                     STR_PRINT(m), STR_PRINT(target.name));
            add(program, findings, "CFG004", unit, i, message, target.name);
        }
    }
}

FindingList cfg_check(const Program *program) {
    FindingList findings;
    finding_list_init(&findings, program->arena);
    bool **live = cfg_reachable(program);
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const ProgramSection *section = vec_at(&view->sections, s);
            bool in_unreachable_run = false;
            for (size_t k = 0; k < section->statements.count; k++) {
                size_t i = *(size_t *)vec_at(&section->statements, k);
                const NasmOperation *instruction = program_instruction(program, u, i);
                if (instruction == nullptr) {
                    continue;
                }
                if (!live[u][i] && !mnemonic_in(instruction->word, PADDING)) {
                    /* One finding at the start of each unreachable run (padding ignored). */
                    if (!in_unreachable_run) {
                        in_unreachable_run = true;
                        add(program, &findings, "CFG003", u, i,
                            STR_LIT("codigo inalcancavel: nenhum caminho (queda de fluxo, salto, "
                                    "call ou endereco tomado) chega a esta instrucao"),
                            (Str){ 0 });
                    }
                } else if (live[u][i]) {
                    in_unreachable_run = false;
                }
                if (live[u][i]) {
                    check_instruction(program, &findings, u, section->name, i, instruction);
                }
            }
        }
    }
    return findings;
}
