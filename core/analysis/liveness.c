/*
 * analysis/liveness.c — backward liveness to a fixed point, inside and across functions.
 */
#include "analysis/liveness.h"

#include "analysis/cfg.h"
#include "analysis/effects.h"
#include "analysis/flow.h"
#include "analysis/mnemonics.h"

constexpr int MAX_ROUNDS = 20;
constexpr int MAX_FUNCTION_ROUNDS = 200;

/* rip, which an indirect call through [rip + x] reads. It is not a family the analysis
   tracks, but the Python version kept it in its sets, and it decides when they change. */
constexpr RegSet RIP = (RegSet)1 << 63;

/* The registers the rule follows: the general ones except rsp and rbp, and xmm0-15. */
static RegSet all_tracked(void) {
    RegSet all = 0;
    for (int r = 0; r < REG_XMM0 + 16; r++) {
        if (r != REG_RSP && r != REG_RBP) {
            all |= regset_of(r);
        }
    }
    return all;
}

/* Instructions whose only effect is writing their first operand. */
static const char *const REPORTABLE[] = {
    "mov", "movzx", "movsx", "movsxd", "lea", "movss", "movsd", "movaps", "movups", "movapd",
    "movupd", "movd", "movq", "movdqa", "movdqu", "cvtsi2ss", "cvtsi2sd", "cvtss2sd",
    "cvtsd2ss", "cvttss2si", "cvttsd2si", "cvtss2si", "cvtsd2si", "vmovss", "vmovsd",
    "vmovaps", "vmovups", "vmovdqa", "vmovdqu", nullptr,
};

/* Registers some instructions read without naming them. */
static RegSet implicit_reads(Str m) {
    static const char *const RCX_READERS[] = {
        "loop", "loope", "loopne", "loopz", "loopnz", "jrcxz", "jecxz", "jcxz", nullptr,
    };
    if (mnemonic_in(m, RCX_READERS)) {
        return regset_of(REG_RCX);
    }
    if (str_equal(m, STR_LIT("xlat")) || str_equal(m, STR_LIT("xlatb"))) {
        return regset_of(REG_RAX) | regset_of(REG_RBX);
    }
    if (str_equal(m, STR_LIT("cmpxchg"))) {
        return regset_of(REG_RAX);
    }
    if (str_equal(m, STR_LIT("in"))) {
        return regset_of(REG_RDX);
    }
    if (str_equal(m, STR_LIT("out"))) {
        return regset_of(REG_RAX) | regset_of(REG_RDX);
    }
    if (str_equal(m, STR_LIT("insb"))) {
        return regset_of(REG_RDX) | regset_of(REG_RDI);
    }
    if (str_equal(m, STR_LIT("outsb"))) {
        return regset_of(REG_RDX) | regset_of(REG_RSI);
    }
    return 0;
}

/* Writes that keep part of the old xmm value. */
static bool writes_part_of_xmm(const NasmOperation *instruction) {
    static const char *const PREFIXES[] = {
        "pinsr", "vpinsr", "insertps", "movlp", "movhp", "cvtsi2", nullptr,
    };
    Str m = instruction->word;
    bool is_scalar_move = str_equal(m, STR_LIT("movss")) || str_equal(m, STR_LIT("movsd"));
    if (is_scalar_move && instruction->operand_count == 2
        && instruction->operands[1].kind == NASM_OPERAND_REGISTER) {
        return true;
    }
    for (const char *const *prefix = PREFIXES; *prefix != nullptr; prefix++) {
        if (str_starts_with(m, str_from_cstr(*prefix))) {
            return true;
        }
    }
    return false;
}

typedef struct {
    const Program *program;
    const Prototypes *prototypes;
    RegSet all;
    RegSet *entry_live;         /* [function index] */
    RegSet *extra_return;       /* [function index]: what callers read after the call */
    bool *is_open_return;       /* [function index]: its ret goes somewhere unknown */
    Vec *results;               /* [function index]: Liveness, empty when not converged */
} Liveness;

/* The live registers after one instruction of a function. */
typedef struct {
    size_t statement;
    RegSet live;
} LiveOut;

static RegSet register_of(const NasmRegister *reg) {
    if (reg->bank == NASM_BANK_IP) {
        return RIP;
    }
    int family = regset_family(reg);
    return family != REG_NONE ? regset_of(family) : 0;
}

static RegSet call_reads(const Liveness *liveness, size_t unit,
                         const NasmOperation *instruction) {
    const Program *program = liveness->program;
    Target target = program_target(program, unit, instruction);
    if (target.kind == TARGET_FUNCTION) {
        return liveness->entry_live[target.function->index];
    }
    if (target.kind == TARGET_LABEL) {
        return liveness->all;
    }
    const Abi *abi = project_abi_of(program->project, target.name, false);
    RegSet reads = abi_argument_set(abi) | regset_of(REG_RAX);
    const CFunction *prototype = target.name.length > 0
                                     ? prototypes_function(liveness->prototypes, target.name)
                                     : nullptr;
    if (prototype != nullptr && !prototype->is_variadic) {
        size_t count = prototype->parameters.count;
        bool is_float[32] = { 0 };
        int registers[32];
        count = count < 32 ? count : 32;
        for (size_t p = 0; p < count; p++) {
            is_float[p] = ((CParameter *)vec_at(&prototype->parameters, p))->type.kind
                          == CTYPE_FLOAT;
        }
        abi_argument_registers(abi, is_float, count, registers);
        reads = 0;
        for (size_t p = 0; p < count; p++) {
            if (registers[p] != REG_NONE) {
                reads |= regset_of(registers[p]);
            }
        }
    }
    /* call rax, call [rbx + 8]: the registers of the operand. */
    for (size_t k = 0; k < instruction->operand_count; k++) {
        const NasmOperand *operand = &instruction->operands[k];
        if (operand->kind == NASM_OPERAND_MEMORY) {
            const NasmRegister *parts[] = { operand->memory.base, operand->memory.index };
            for (int p = 0; p < 2; p++) {
                if (parts[p] != nullptr) {
                    reads |= register_of(parts[p]);
                }
            }
        } else if (operand->kind == NASM_OPERAND_REGISTER) {
            reads |= register_of(&operand->reg);
        }
    }
    return reads;
}

static RegSet return_live(const Liveness *liveness, const Function *function) {
    if (liveness->is_open_return[function->index]) {
        return liveness->all;
    }
    const Abi *abi = project_abi_of(liveness->program->project, function->name, true);
    RegSet base = regset_of(REG_RAX) | regset_of(REG_RDX) | regset_of(REG_XMM0)
                  | regset_of(REG_XMM0 + 1) | abi->callee_saved;
    return (base & liveness->all) | liveness->extra_return[function->index];
}

/* The registers live before an instruction, given those live after it. */
static RegSet step(const Liveness *liveness, size_t unit, const NasmOperation *instruction,
                   RegSet live_out) {
    Str m = instruction->word;
    if (str_equal(m, STR_LIT("call"))) {
        Target target = program_target(liveness->program, unit, instruction);
        RegSet killed = 0;
        if (target.kind == TARGET_EXTERNAL || target.kind == TARGET_INDIRECT) {
            /* An external call sets rax and xmm0. The other caller-saved registers it
               destroys are not "dead" here: code that reads them later is ABI002, not
               REG001. */
            killed = regset_of(REG_RAX) | regset_of(REG_XMM0);
        }
        return (live_out & ~killed) | call_reads(liveness, unit, instruction);
    }
    Effects effects = effects_of(instruction);
    RegSet kill = 0;
    for (int w = 0; w < effects.write_count; w++) {
        int family = effects.writes[w];
        bool keeps_part = regset_has(effects.partial, family)
                          || (family >= REG_XMM0 && writes_part_of_xmm(instruction));
        if (!keeps_part) {
            kill |= regset_of(family);
        }
    }
    RegSet reads = effects.reads | implicit_reads(m);
    if (str_equal(m, STR_LIT("int")) || str_equal(m, STR_LIT("syscall"))
        || str_equal(m, STR_LIT("sysenter"))) {
        reads |= liveness->all;
    }
    return (live_out & ~kill) | (reads & liveness->all);
}

/* The registers live after an instruction with no successor inside the function. */
static RegSet exit_live(const Liveness *liveness, const Function *function, size_t unit,
                        const NasmOperation *instruction) {
    Str m = instruction->word;
    if (mnemonic_is_return(m)) {
        return return_live(liveness, function);
    }
    if (mnemonic_is_stop(m)
        || (str_equal(m, STR_LIT("call"))
            && cfg_is_terminator(liveness->program, unit, instruction))) {
        return 0;
    }
    return liveness->all;   /* a tail call, an indirect jump, a jump out */
}

typedef struct {
    size_t successors[2];
    int count;
} Successors;

/* The live registers after each instruction of the function (LiveOut, in the order the
   Python version filled its dict), or an empty list when it did not settle. */
static Vec analyze(const Liveness *liveness, const Function *function) {
    const Program *program = liveness->program;
    Arena *arena = program->arena;
    size_t unit = function->unit;
    size_t count = program_unit(program, unit)->table->statements.count;
    bool *seen = arena_alloc(arena, count + 1);
    Successors *successors = arena_alloc(arena, count * sizeof(Successors) + 1);
    Vec nodes;                  /* size_t, in depth-first order */
    vec_init(&nodes, arena, sizeof(size_t));
    Vec stack;
    vec_init(&stack, arena, sizeof(size_t));
    *(size_t *)vec_push(&stack) = function->entry;
    while (stack.count > 0) {
        size_t i = *(size_t *)vec_at(&stack, stack.count - 1);
        stack.count -= 1;
        if (seen[i]) {
            continue;
        }
        seen[i] = true;
        *(size_t *)vec_push(&nodes) = i;
        const NasmOperation *instruction = program_instruction(program, unit, i);
        Successors *next = &successors[i];
        bool stops = str_equal(instruction->word, STR_LIT("call"))
                     && cfg_is_terminator(program, unit, instruction);
        next->count = stops ? 0 : flow_successors(program, function, unit, i, instruction,
                                                  next->successors);
        for (int s = 0; s < next->count; s++) {
            *(size_t *)vec_push(&stack) = next->successors[s];
        }
    }

    RegSet *live_in = arena_alloc(arena, count * sizeof(RegSet) + 1);
    RegSet *live_out = arena_alloc(arena, count * sizeof(RegSet) + 1);
    bool *has_out = arena_alloc(arena, count + 1);
    Vec order;                  /* LiveOut order: statements as first given a value */
    vec_init(&order, arena, sizeof(size_t));
    bool changed = true;
    for (int round = 0; changed && round < MAX_FUNCTION_ROUNDS; round++) {
        changed = false;
        for (size_t n = nodes.count; n-- > 0;) {
            size_t i = *(size_t *)vec_at(&nodes, n);
            const NasmOperation *instruction = program_instruction(program, unit, i);
            const Successors *next = &successors[i];
            RegSet out = 0;
            for (int s = 0; s < next->count; s++) {
                out |= live_in[next->successors[s]];
            }
            if (next->count == 0) {
                out = exit_live(liveness, function, unit, instruction);
            }
            Str m = instruction->word;
            if (str_equal(m, STR_LIT("jmp")) || mnemonic_is_conditional_jump(m)) {
                Target target = program_target(program, unit, instruction);
                bool leaves = target.statement == PROGRAM_NONE || target.unit != unit
                              || (target.kind == TARGET_FUNCTION && target.function != function);
                if (leaves) {
                    out |= liveness->all;
                }
            }
            RegSet in = step(liveness, unit, instruction, out);
            if (!has_out[i] || out != live_out[i] || in != live_in[i]) {
                if (!has_out[i]) {
                    has_out[i] = true;
                    *(size_t *)vec_push(&order) = i;
                }
                live_out[i] = out;
                live_in[i] = in;
                changed = true;
            }
        }
    }
    Vec result;
    vec_init(&result, arena, sizeof(LiveOut));
    if (changed) {
        return result;
    }
    for (size_t k = 0; k < order.count; k++) {
        size_t i = *(size_t *)vec_at(&order, k);
        *(LiveOut *)vec_push(&result) = (LiveOut){ i, live_out[i] };
    }
    return result;
}

static void find_open_returns(Liveness *liveness) {
    const Program *program = liveness->program;
    bool **taken = cfg_address_taken(program);
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->entry != PROGRAM_NONE && taken[function->unit][function->entry]) {
            liveness->is_open_return[f] = true;
        }
    }
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                size_t i = *(size_t *)vec_at(order, k);
                const NasmOperation *op = program_instruction(program, u, i);
                if (op == nullptr || !str_equal(op->word, STR_LIT("jmp"))) {
                    continue;
                }
                Target target = program_target(program, u, op);
                const Function *owner = program_owner(program, u, i);
                if (target.kind == TARGET_FUNCTION && owner != target.function) {
                    liveness->is_open_return[target.function->index] = true;
                }
            }
        }
    }
}

/* Runs the analysis to a fixed point across functions; false when it did not settle. */
static bool run(Liveness *liveness) {
    const Program *program = liveness->program;
    for (int round = 0; round < MAX_ROUNDS; round++) {
        bool changed = false;
        for (size_t f = 0; f < program->functions.count; f++) {
            const Function *function = *(Function **)vec_at(&program->functions, f);
            if (function->entry == PROGRAM_NONE) {
                continue;
            }
            size_t unit = function->unit;
            Vec live = analyze(liveness, function);
            liveness->results[f] = live;
            RegSet entry_in = liveness->all;
            if (live.count > 0) {
                RegSet after_entry = liveness->all;
                for (size_t k = 0; k < live.count; k++) {
                    const LiveOut *at = vec_at(&live, k);
                    if (at->statement == function->entry) {
                        after_entry = at->live;
                    }
                }
                entry_in = step(liveness, unit,
                                program_instruction(program, unit, function->entry),
                                after_entry);
            }
            if (entry_in != liveness->entry_live[f]) {
                liveness->entry_live[f] = entry_in;
                changed = true;
            }
            for (size_t k = 0; k < live.count; k++) {
                const LiveOut *at = vec_at(&live, k);
                const NasmOperation *op = program_instruction(program, unit, at->statement);
                if (!str_equal(op->word, STR_LIT("call"))) {
                    continue;
                }
                Target target = program_target(program, unit, op);
                if (target.kind != TARGET_FUNCTION) {
                    continue;
                }
                RegSet *extra = &liveness->extra_return[target.function->index];
                if ((at->live & ~*extra) != 0) {
                    *extra |= at->live;
                    changed = true;
                }
            }
        }
        if (!changed) {
            return true;
        }
    }
    return false;
}

static void report(const Liveness *liveness, const Function *function, const LiveOut *at,
                   FindingList *findings) {
    const Program *program = liveness->program;
    Arena *arena = program->arena;
    size_t unit = function->unit;
    const NasmOperation *instruction = program_instruction(program, unit, at->statement);
    if (!mnemonic_in(instruction->word, REPORTABLE) || instruction->operand_count == 0
        || instruction->operands[0].kind != NASM_OPERAND_REGISTER) {
        return;
    }
    const NasmOperand *destination = &instruction->operands[0];
    int family = regset_family(&destination->reg);
    if (family == REG_NONE || !regset_has(liveness->all, family)
        || regset_has(at->live, family)) {
        return;
    }
    Str name = nasm_register_name(&destination->reg);
    size_t next = program_next_instruction(program, unit, at->statement);
    const NasmOperation *following = next != PROGRAM_NONE
                                         ? program_instruction(program, unit, next)
                                         : nullptr;
    Str why;
    if (following != nullptr && str_equal(following->word, STR_LIT("call"))) {
        Str callee = program_target(program, unit, following).name;
        why = str_format(arena, "o call %.*s logo a seguir nao le %.*s (nao e argumento dele) e "
                                "o valor e sobrescrito antes de outro uso; confira se o argumento "
                                "foi para o registrador certo",
                         STR_PRINT(callee.length > 0 ? callee : STR_LIT("(indireto)")),
                         STR_PRINT(name));
    } else {
        why = STR_LIT("e sobrescrito ou a funcao termina antes de qualquer uso");
    }
    Str message = str_format(arena, "o valor escrito em %.*s por '%.*s' nunca e lido: %.*s",
                             STR_PRINT(name), STR_PRINT(instruction->word), STR_PRINT(why));
    Finding *finding = program_finding(program, "REG001", unit, at->statement, message,
                                       function);
    finding->subject = name;
    finding_list_add(findings, finding);
}

FindingList liveness_check(const Program *program, const Prototypes *prototypes) {
    Arena *arena = program->arena;
    size_t count = program->functions.count;
    Liveness liveness = { .program = program, .prototypes = prototypes, .all = all_tracked() };
    liveness.entry_live = arena_alloc(arena, count * sizeof(RegSet) + 1);
    liveness.extra_return = arena_alloc(arena, count * sizeof(RegSet) + 1);
    liveness.is_open_return = arena_alloc(arena, count + 1);
    liveness.results = arena_alloc(arena, count * sizeof(Vec) + 1);
    for (size_t f = 0; f < count; f++) {
        liveness.entry_live[f] = liveness.all;
    }
    find_open_returns(&liveness);

    FindingList findings;
    finding_list_init(&findings, arena);
    if (!run(&liveness)) {
        return findings;
    }
    for (size_t f = 0; f < count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        const Vec *live = &liveness.results[f];
        if (function->entry == PROGRAM_NONE) {
            continue;
        }
        for (size_t k = 0; k < live->count; k++) {
            report(&liveness, function, vec_at(live, k), &findings);
        }
    }
    return findings;
}
