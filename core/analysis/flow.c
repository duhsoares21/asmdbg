/*
 * analysis/flow.c — walks of each function: the comparison waiting for its Jcc, the flag
 * combinations still possible, and the direction flag.
 */
#include "analysis/flow.h"

#include "analysis/mnemonics.h"

/* Comparisons: their flags are meant for a Jcc (the scalar float ones set EFLAGS too). */
static const char *const COMPARES[] = {
    "cmp", "test", "ptest", "vptest", "comiss", "ucomiss", "comisd", "ucomisd", "vcomiss",
    "vucomiss", "vcomisd", "vucomisd", nullptr,
};

/* Instructions that write flags (replacing those of an earlier comparison). */
static const char *const FLAG_WRITERS[] = {
    "add", "adc", "sub", "sbb", "and", "or", "xor", "cmp", "test", "inc", "dec", "neg", "not",
    "mul", "imul", "div", "idiv", "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "shld",
    "shrd", "bt", "bts", "btr", "btc", "bsf", "bsr", "popcnt", "lzcnt", "tzcnt", "xadd",
    "cmpxchg", "cmpxchg8b", "cmpxchg16b", "andn", "bextr", "blsi", "blsr", "blsmsk", "bzhi",
    "adcx", "adox", "scasb", "scasw", "scasd", "scasq", "cmpsb", "cmpsw", "cmpsd", "cmpsq",
    "clc", "stc", "cmc", "popf", "popfd", "popfq", "sahf", "call", "syscall", nullptr,
};

/* Read the flags on purpose (they use the comparison) and write them too. */
static const char *const FLAG_READ_WRITE[] = {
    "adc", "sbb", "rcl", "rcr", "adcx", "adox", nullptr,
};

static const char *const CF_ONLY_JUMPS[] = { "jc", "jb", "jnae", "jnc", "jae", "jnb", nullptr };

static const char *const POPF[] = { "popf", "popfq", "popfd", nullptr };

/* A Jcc that reads flags: the conditional jumps except jcxz, loop and xbegin. */
static bool is_flag_jump(Str m) {
    static const char *const OTHERS[] = {
        "jcxz", "jecxz", "jrcxz", "loop", "loope", "loopne", "loopz", "loopnz", "xbegin",
        nullptr,
    };
    return mnemonic_is_conditional_jump(m) && !mnemonic_in(m, OTHERS);
}

static bool is_writer(Str m) {
    return mnemonic_in(m, FLAG_WRITERS) || mnemonic_in(m, COMPARES);
}

/* Uses the flags of the comparison without writing them. */
static bool consumes_flags(Str m) {
    static const char *const SAVES[] = { "pushf", "pushfq", "pushfd", "lahf", nullptr };
    return is_flag_jump(m) || str_starts_with(m, STR_LIT("set"))
           || str_starts_with(m, STR_LIT("cmov")) || mnemonic_in(m, SAVES);
}

int flow_successors(const Program *program, const Function *function, size_t unit,
                    size_t statement, const NasmOperation *instruction, size_t successors[2]) {
    Str m = instruction->word;
    if (mnemonic_is_return(m) || mnemonic_is_stop(m)) {
        return 0;
    }
    int count = 0;
    size_t next = program_next_instruction(program, unit, statement);
    bool is_jmp = str_equal(m, STR_LIT("jmp"));
    if (!is_jmp && next != PROGRAM_NONE) {
        successors[count++] = next;
    }
    if (is_jmp || mnemonic_is_conditional_jump(m)) {
        Target target = program_target(program, unit, instruction);
        if (target.kind == TARGET_FUNCTION && target.function != function) {
            return count;
        }
        if (target.statement != PROGRAM_NONE && target.unit == unit) {
            successors[count++] = target.statement;
        }
    }
    return count;
}

static const Function *function_at(const Program *program, size_t f) {
    return *(Function **)vec_at(&program->functions, f);
}

static size_t statement_count(const Program *program, size_t unit) {
    return program_unit(program, unit)->table->statements.count;
}

/* ------------------------------------------------------------------ FLAGS001 */

/* The state of the last comparison on a path. */
typedef enum : uint8_t {
    PENDING_NONE,
    PENDING_LIVE,               /* its flags wait for a Jcc */
    PENDING_CLOBBERED,          /* another instruction wrote over them */
    PENDING_CLOBBERED_KEEP_CF,  /* inc/dec wrote over them, CF still the comparison's */
    PENDING_CONSUMED,           /* a Jcc or another reader used them */
    PENDING_STATES,
} Pending;

typedef struct {
    size_t statement;
    Pending pending;
    size_t clobber;             /* the instruction that wrote over the flags */
} FlagsItem;

static Pending after_instruction(Str m, Pending pending, size_t statement, size_t *clobber) {
    if (mnemonic_in(m, FLAG_READ_WRITE)) {
        *clobber = PROGRAM_NONE;
        return PENDING_NONE;
    }
    if (mnemonic_in(m, COMPARES)) {
        *clobber = PROGRAM_NONE;
        return PENDING_LIVE;
    }
    if (consumes_flags(m)) {
        return pending == PENDING_LIVE ? PENDING_CONSUMED : PENDING_NONE;
    }
    if (is_writer(m)) {
        if (pending == PENDING_LIVE || pending == PENDING_CLOBBERED_KEEP_CF) {
            bool keeps_cf = str_equal(m, STR_LIT("inc")) || str_equal(m, STR_LIT("dec"));
            *clobber = statement;
            return keeps_cf ? PENDING_CLOBBERED_KEEP_CF : PENDING_CLOBBERED;
        }
        if (pending == PENDING_CONSUMED) {
            return PENDING_NONE;
        }
    }
    return pending;
}

FindingList flow_check_flags(const Program *program) {
    Arena *arena = program->arena;
    FindingList findings;
    finding_list_init(&findings, arena);
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = function_at(program, f);
        if (function->entry == PROGRAM_NONE) {
            continue;
        }
        size_t unit = function->unit;
        bool *seen = arena_alloc(arena, statement_count(program, unit) * PENDING_STATES + 1);
        Vec work;
        vec_init(&work, arena, sizeof(FlagsItem));
        *(FlagsItem *)vec_push(&work) = (FlagsItem){ function->entry, PENDING_NONE,
                                                     PROGRAM_NONE };
        for (size_t taken = 0; taken < work.count; taken++) {
            FlagsItem item = *(FlagsItem *)vec_at(&work, taken);
            bool *was_seen = &seen[item.statement * PENDING_STATES + item.pending];
            if (*was_seen) {
                continue;
            }
            *was_seen = true;
            const NasmOperation *instruction = program_instruction(program, unit,
                                                                   item.statement);
            Str m = instruction->word;
            bool uses_clobbered = item.pending == PENDING_CLOBBERED
                                  || (item.pending == PENDING_CLOBBERED_KEEP_CF
                                      && !mnemonic_in(m, CF_ONLY_JUMPS));
            if (is_flag_jump(m) && uses_clobbered) {
                Str message = str_format(arena, "as flags do CMP/TEST anterior foram substituidas "
                                                "antes de %.*s; o salto usa as flags da instrucao "
                                                "intermediaria (em 'related')",
                                         STR_PRINT(m));
                Finding *finding = program_finding(program, "FLAGS001", unit, item.statement,
                                                   message, function);
                if (item.clobber != PROGRAM_NONE) {
                    *(FindingLocation *)vec_push(&finding->related) = program_location(
                        program, program_site(program, unit, item.clobber));
                }
                finding_list_add(&findings, finding);
            }
            size_t clobber = item.clobber;
            Pending pending = after_instruction(m, item.pending, item.statement, &clobber);
            size_t successors[2];
            int count = flow_successors(program, function, unit, item.statement, instruction,
                                        successors);
            for (int s = 0; s < count; s++) {
                *(FlagsItem *)vec_push(&work) = (FlagsItem){ successors[s], pending, clobber };
            }
        }
    }
    return findings;
}

/* ------------------------------------------------------------------ ABI003 */

typedef enum : uint8_t {
    DIRECTION_CLEAR,
    DIRECTION_SET,
    DIRECTION_UNKNOWN,          /* after popf */
    DIRECTION_STATES,
} Direction;

typedef struct {
    size_t statement;
    Direction direction;
} DirectionItem;

static bool is_tail_call(const Program *program, const Function *function, size_t unit,
                         const NasmOperation *instruction) {
    if (!str_equal(instruction->word, STR_LIT("jmp"))) {
        return false;
    }
    Target target = program_target(program, unit, instruction);
    switch (target.kind) {
    case TARGET_EXTERNAL:
        return true;
    case TARGET_FUNCTION:
        return target.function != function;
    case TARGET_INDIRECT: {
        /* A jump table stays inside the function. */
        const NasmOperand *first = instruction->operand_count > 0 ? &instruction->operands[0]
                                                                  : nullptr;
        return !(first != nullptr && first->kind == NASM_OPERAND_MEMORY
                 && first->memory.index != nullptr);
    }
    case TARGET_LABEL:
        return false;
    }
    return false;
}

FindingList flow_check_direction_flag(const Program *program) {
    Arena *arena = program->arena;
    FindingList findings;
    finding_list_init(&findings, arena);
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = function_at(program, f);
        if (function->entry == PROGRAM_NONE) {
            continue;
        }
        size_t unit = function->unit;
        bool *seen = arena_alloc(arena, statement_count(program, unit) * DIRECTION_STATES + 1);
        Vec work;
        vec_init(&work, arena, sizeof(DirectionItem));
        /* The ABI guarantees DF clear at the entry. */
        *(DirectionItem *)vec_push(&work) = (DirectionItem){ function->entry, DIRECTION_CLEAR };
        for (size_t taken = 0; taken < work.count; taken++) {
            DirectionItem item = *(DirectionItem *)vec_at(&work, taken);
            bool *was_seen = &seen[item.statement * DIRECTION_STATES + item.direction];
            if (*was_seen) {
                continue;
            }
            *was_seen = true;
            const NasmOperation *instruction = program_instruction(program, unit,
                                                                   item.statement);
            Str m = instruction->word;
            bool is_call = str_equal(m, STR_LIT("call"));
            bool is_return = mnemonic_is_return(m);
            bool is_boundary = is_call || is_return
                               || is_tail_call(program, function, unit, instruction);
            if (item.direction == DIRECTION_SET && is_boundary) {
                const char *what = is_call ? "call" : is_return ? "retorno" : "tail call";
                Str message = str_format(arena, "%s com DF ativo (std sem cld); execute cld antes "
                                                "para cumprir a ABI",
                                         what);
                finding_list_add(&findings, program_finding(program, "ABI003", unit,
                                                             item.statement, message, function));
            }
            Direction direction = item.direction;
            if (str_equal(m, STR_LIT("std"))) {
                direction = DIRECTION_SET;
            } else if (str_equal(m, STR_LIT("cld")) || is_call) {
                direction = DIRECTION_CLEAR;
            } else if (mnemonic_in(m, POPF)) {
                direction = DIRECTION_UNKNOWN;
            }
            size_t successors[2];
            int count = flow_successors(program, function, unit, item.statement, instruction,
                                        successors);
            for (int s = 0; s < count; s++) {
                *(DirectionItem *)vec_push(&work) = (DirectionItem){ successors[s], direction };
            }
        }
    }
    return findings;
}

/* ------------------------------------------------------------------ FLAGS002 */

/* A set of flag combinations: bit c stands for the combination c of CF, ZF, SF, OF, PF. */
typedef uint32_t FlagCombinations;

constexpr FlagCombinations ALL_COMBINATIONS = 0xFFFFFFFF;
constexpr int CF = 1;
constexpr int ZF = 2;
constexpr int SF = 4;
constexpr int OF = 8;
constexpr int PF = 16;

/* Whether the condition `cc` (the Jcc without its 'j') holds for the flags `c`. */
static bool condition_holds(Str cc, int c) {
    bool cf = c & CF;
    bool zf = c & ZF;
    bool sf = c & SF;
    bool of = c & OF;
    bool pf = c & PF;
    struct {
        const char *names[4];
        bool value;
    } conditions[] = {
        { { "o" }, of },
        { { "no" }, !of },
        { { "b", "c", "nae" }, cf },
        { { "ae", "nb", "nc" }, !cf },
        { { "e", "z" }, zf },
        { { "ne", "nz" }, !zf },
        { { "be", "na" }, cf || zf },
        { { "a", "nbe" }, !cf && !zf },
        { { "s" }, sf },
        { { "ns" }, !sf },
        { { "p", "pe" }, pf },
        { { "np", "po" }, !pf },
        { { "l", "nge" }, sf != of },
        { { "ge", "nl" }, sf == of },
        { { "le", "ng" }, zf || sf != of },
        { { "g", "nle" }, !zf && sf == of },
    };
    for (size_t i = 0; i < sizeof(conditions) / sizeof(conditions[0]); i++) {
        if (mnemonic_in(cc, conditions[i].names)) {
            return conditions[i].value;
        }
    }
    return false;
}

/* The combinations of `combinations` for which the jump is taken. */
static FlagCombinations taken_when(Str jump, FlagCombinations combinations) {
    Str cc = str_slice(jump, 1, jump.length);
    FlagCombinations taken = 0;
    for (int c = 0; c < 32; c++) {
        if ((combinations >> c & 1) && condition_holds(cc, c)) {
            taken |= (FlagCombinations)1 << c;
        }
    }
    return taken;
}

/* Instructions that surely do not change EFLAGS (anything else resets the set to "any"). */
static bool preserves_flags(Str m) {
    static const char *const PRESERVE[] = {
        "mov", "movzx", "movsx", "movsxd", "lea", "push", "pop", "xchg", "nop", "not", "bswap",
        "cdq", "cqo", "cwd", "cdqe", "cbw", "cwde", "jmp", nullptr,
    };
    static const char *const PRESERVE_PREFIXES[] = {
        "mov", "vmov", "cvt", "vcvt", "set", "cmov", "pshuf", "punpck", "unpck", "shufp",
        "vshufp", nullptr,
    };
    static const char *const SSE_OPERATIONS[] = {
        "add", "sub", "mul", "div", "min", "max", "sqrt", "and", "andn", "or", "xor", nullptr,
    };
    static const char *const SSE_TYPES[] = { "ss", "sd", "ps", "pd", nullptr };
    if (mnemonic_in(m, PRESERVE)) {
        return true;
    }
    for (const char *const *prefix = PRESERVE_PREFIXES; *prefix != nullptr; prefix++) {
        if (str_starts_with(m, str_from_cstr(*prefix))) {
            return true;
        }
    }
    /* Scalar and packed SSE arithmetic: [v]addss, [v]andnpd... */
    Str rest = str_starts_with(m, STR_LIT("v")) ? str_slice(m, 1, m.length) : m;
    if (rest.length < 2 || !mnemonic_in(str_slice(rest, rest.length - 2, rest.length),
                                        SSE_TYPES)) {
        return false;
    }
    return mnemonic_in(str_slice(rest, 0, rest.length - 2), SSE_OPERATIONS);
}

typedef struct {
    size_t statement;
    FlagCombinations combinations;
    size_t writer;              /* the last flag writer, or PROGRAM_NONE */
} BranchItem;

typedef struct {
    bool is_set;
    FlagCombinations combinations;
    size_t writer;
} BranchState;

static int popcount(FlagCombinations set) {
    int count = 0;
    for (; set != 0; set &= set - 1) {
        count += 1;
    }
    return count;
}

static void report_decided(const Program *program, const Function *function, size_t unit,
                           size_t i, const BranchState *state, FindingList *findings) {
    Arena *arena = program->arena;
    Str m = program_instruction(program, unit, i)->word;
    FlagCombinations taken = taken_when(m, state->combinations);
    if (taken != 0 && popcount(taken) < popcount(state->combinations)) {
        return;
    }
    const char *how = taken != 0 ? "sempre tomado" : "nunca tomado";
    const char *advice = taken != 0 ? "use jmp" : "remova o salto ou corrija a condicao";
    Str message;
    if (state->writer != PROGRAM_NONE) {
        Str writer = program_instruction(program, unit, state->writer)->word;
        message = str_format(arena, "%.*s e %s: os saltos anteriores sobre as mesmas flags (do "
                                    "'%.*s' em 'related') ja decidiram este caso; %s",
                             STR_PRINT(m), how, STR_PRINT(writer), advice);
    } else {
        message = str_format(arena, "%.*s e %s; %s", STR_PRINT(m), how, advice);
    }
    Finding *finding = program_finding(program, "FLAGS002", unit, i, message, function);
    if (state->writer != PROGRAM_NONE) {
        *(FindingLocation *)vec_push(&finding->related) = program_location(
            program, program_site(program, unit, state->writer));
    }
    finding_list_add(findings, finding);
}

FindingList flow_check_decided_branches(const Program *program) {
    Arena *arena = program->arena;
    FindingList findings;
    finding_list_init(&findings, arena);
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = function_at(program, f);
        if (function->entry == PROGRAM_NONE) {
            continue;
        }
        size_t unit = function->unit;
        BranchState *states = arena_alloc(arena, statement_count(program, unit)
                                                     * sizeof(BranchState) + 1);
        Vec order;              /* size_t: statements in the order they got a state */
        vec_init(&order, arena, sizeof(size_t));
        Vec work;
        vec_init(&work, arena, sizeof(BranchItem));
        *(BranchItem *)vec_push(&work) = (BranchItem){ function->entry, ALL_COMBINATIONS,
                                                       PROGRAM_NONE };
        for (size_t taken_item = 0; taken_item < work.count; taken_item++) {
            BranchItem item = *(BranchItem *)vec_at(&work, taken_item);
            size_t i = item.statement;
            BranchState *state = &states[i];
            if (state->is_set) {
                FlagCombinations merged = state->combinations | item.combinations;
                size_t writer = state->writer == item.writer ? state->writer : PROGRAM_NONE;
                if (merged == state->combinations && writer == state->writer) {
                    continue;
                }
                item.combinations = merged;
                item.writer = writer;
            } else {
                *(size_t *)vec_push(&order) = i;
            }
            *state = (BranchState){ true, item.combinations, item.writer };

            const NasmOperation *instruction = program_instruction(program, unit, i);
            Str m = instruction->word;
            size_t successors[2];
            int count = flow_successors(program, function, unit, i, instruction, successors);
            if (is_flag_jump(m)) {
                FlagCombinations taken = taken_when(m, item.combinations);
                FlagCombinations falls = item.combinations & ~taken;
                size_t next = program_next_instruction(program, unit, i);
                size_t target = program_target(program, unit, instruction).statement;
                for (int s = 0; s < count; s++) {
                    bool is_fall = successors[s] == next && successors[s] != target;
                    *(BranchItem *)vec_push(&work) = (BranchItem){
                        successors[s], is_fall ? falls : taken, item.writer,
                    };
                }
                continue;
            }
            if (!preserves_flags(m)) {
                item.combinations = ALL_COMBINATIONS;
                item.writer = i;
            }
            for (int s = 0; s < count; s++) {
                *(BranchItem *)vec_push(&work) = (BranchItem){ successors[s], item.combinations,
                                                               item.writer };
            }
        }
        for (size_t k = 0; k < order.count; k++) {
            size_t i = *(size_t *)vec_at(&order, k);
            Str m = program_instruction(program, unit, i)->word;
            if (is_flag_jump(m) && states[i].combinations != ALL_COMBINATIONS) {
                report_decided(program, function, unit, i, &states[i], &findings);
            }
        }
    }
    return findings;
}
