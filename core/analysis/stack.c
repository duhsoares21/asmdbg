/*
 * analysis/stack.c — the walk of each context, instruction by instruction.
 *
 * States are values: each successor gets its own copy, and the shadow-space levels are a
 * linked list that copies share (a push adds a node on top, a pop goes back to the node
 * below), so a copy costs nothing.
 */
#include "analysis/stack.h"

#include <stdlib.h>

#include "analysis/access.h"
#include "analysis/mnemonics.h"

constexpr int UNKNOWN_ALIGNMENT = -1;
constexpr int64_t CORRECT_ENTRY = 8;    /* RSP mod 16 right after a call */
constexpr int SYSV_RED_ZONE = 128;

typedef struct {
    bool is_known;
    int64_t bytes;
} Depth;

static const Depth UNKNOWN_DEPTH = { false, 0 };

/* One level of the shadow-space count: the bytes reserved by `sub rsp` since the push that
   opened the level. */
typedef struct Shadow Shadow;
struct Shadow {
    int64_t reserved;
    const Shadow *below;
};

typedef struct {
    Depth depth;
    int alignment;              /* RSP mod 16, or UNKNOWN_ALIGNMENT */
    bool has_frame;             /* rbp holds the RSP of a known moment */
    Depth frame_depth;
    int frame_alignment;
    const Shadow *shadow;       /* never nullptr */
    size_t cause;               /* the instruction that made depth and alignment unknown */
} State;

typedef struct Context Context;

/* A call into a context: the calling context and the call instruction. */
typedef struct {
    Context *caller;
    size_t unit;
    size_t statement;
} CallSite;

struct Context {
    size_t id;                  /* in StackAnalysis.contexts */
    const Function *function;
    int entry;                  /* e: RSP mod 16 at the entry */
    bool has_caller;
    CallSite caller;            /* the call that created the context */
    /* Other calls that enter the function with the same e (it is analyzed once). */
    Vec more_callers;           /* CallSite */
};

/* STK002 is reported once per function: the calls aligned by luck, and the calls that made
   the function enter misaligned. */
typedef struct {
    const Function *function;
    Context *first;
    Vec calls;                  /* CallSite with caller == nullptr: (unit, statement) */
    Vec entries;                /* idem */
} Lucky;

typedef struct {
    size_t unit;
    size_t statement;
    Vec contexts;               /* Context * that reached the call misaligned */
} MisalignedCall;

typedef struct {
    const Program *program;
    Arena *arena;
    FindingList findings;
    Vec contexts;               /* Context *, in order of creation */
    Context **by_function;      /* [function index * 16 + e] */
    Vec queue;                  /* Context *: contexts to analyze, from `next` on */
    size_t next;
    Str **causes;               /* [unit][statement]: why it made the stack unknown */
    StackDepth **depths;        /* [unit][statement] */
    bool *is_leaf;              /* [function index]: has no call */
    Vec lucky;                  /* Lucky */
    Vec misaligned;             /* MisalignedCall */
} StackAnalysis;

/* ------------------------------------------------------------------ states */

static int64_t modulo_16(int64_t value) {
    return ((value % 16) + 16) % 16;
}

static Depth depth_plus(Depth depth, int64_t bytes) {
    return depth.is_known ? (Depth){ true, depth.bytes + bytes } : depth;
}

static int alignment_minus(int alignment, int64_t bytes) {
    return alignment == UNKNOWN_ALIGNMENT ? alignment : (int)modulo_16(alignment - bytes);
}

static const Shadow *new_shadow(Arena *arena, int64_t reserved, const Shadow *below) {
    Shadow *level = arena_alloc(arena, sizeof(Shadow));
    level->reserved = reserved;
    level->below = below;
    return level;
}

/* The first level, opened at the entry. */
static const Shadow *bottom_shadow(const Shadow *shadow) {
    while (shadow->below != nullptr) {
        shadow = shadow->below;
    }
    return shadow;
}

/* `bytes` pushed (negative: popped). A push opens a shadow level, a pop closes one. */
static State push(Arena *arena, State state, int64_t bytes) {
    state.depth = depth_plus(state.depth, bytes);
    state.alignment = alignment_minus(state.alignment, bytes);
    if (bytes > 0) {
        state.shadow = new_shadow(arena, 0, state.shadow);
    } else if (bytes < 0 && state.shadow->below != nullptr) {
        state.shadow = state.shadow->below;
    }
    return state;
}

/* `sub rsp, bytes` (negative: add): counts toward the current shadow level. */
static State reserve(Arena *arena, State state, int64_t bytes) {
    state.depth = depth_plus(state.depth, bytes);
    state.alignment = alignment_minus(state.alignment, bytes);
    int64_t reserved = state.shadow->reserved + bytes;
    state.shadow = new_shadow(arena, reserved > 0 ? reserved : 0, state.shadow->below);
    return state;
}

/* The state after `mov rsp, rbp` or `leave`: back to the frame, the shadow levels back to
   the first. The cause stays only while the depth is still unknown. */
static State restore_frame(Arena *arena, State state) {
    State restored = state;
    restored.depth = state.frame_depth;
    restored.alignment = state.frame_alignment;
    restored.shadow = new_shadow(arena, bottom_shadow(state.shadow)->reserved, nullptr);
    restored.cause = state.frame_depth.is_known ? PROGRAM_NONE : state.cause;
    return restored;
}

static void save_frame(State *state) {
    state->has_frame = true;
    state->frame_depth = state->depth;
    state->frame_alignment = state->alignment;
}

/* ------------------------------------------------------------------ operands */

static bool is_register(const NasmOperand *operand, int family) {
    return operand != nullptr && operand->kind == NASM_OPERAND_REGISTER
           && operand->reg.bank == NASM_BANK_GPR && regset_family(&operand->reg) == family;
}

static int register_family(const NasmRegister *reg) {
    return reg != nullptr && reg->bank == NASM_BANK_GPR ? regset_family(reg) : REG_NONE;
}

static bool immediate_value(const StackAnalysis *analysis, size_t unit,
                            const NasmOperand *operand, int64_t *value) {
    return operand != nullptr && operand->kind == NASM_OPERAND_IMMEDIATE
           && program_constant(analysis->program, unit, &operand->expr, value);
}

/* The displacement of a memory operand: 0 when absent, false when not a known number. */
static bool displacement_value(const StackAnalysis *analysis, size_t unit,
                               const NasmMemory *memory, int64_t *value) {
    *value = 0;
    return memory->displacement == nullptr
           || program_constant(analysis->program, unit, memory->displacement, value);
}

/* ------------------------------------------------------------------ findings */

typedef struct {
    Vec related;                /* FindingLocation */
    Vec chain;                  /* Str */
    bool has_origin;
    FindingLocation origin;
    Str subject;
} Extras;

static Extras no_extras(Arena *arena) {
    Extras extras = { 0 };
    vec_init(&extras.related, arena, sizeof(FindingLocation));
    vec_init(&extras.chain, arena, sizeof(Str));
    return extras;
}

static void report(StackAnalysis *analysis, const char *rule, size_t unit, size_t statement,
                   Str message, const Context *context, Extras extras) {
    const Program *program = analysis->program;
    const Function *owner = program_owner(program, unit, statement);
    FindingLocation place = program_location(program, program_site(program, unit, statement));
    Finding *finding = finding_new(analysis->arena, rule, place, message,
                                   owner != nullptr ? owner->name : context->function->name);
    finding->related = extras.related;
    finding->chain = extras.chain;
    finding->has_origin = extras.has_origin;
    finding->origin = extras.origin;
    finding->subject = extras.subject;
    finding_list_add(&analysis->findings, finding);
}

static void report_plain(StackAnalysis *analysis, const char *rule, size_t unit,
                         size_t statement, Str message, const Context *context) {
    report(analysis, rule, unit, statement, message, context, no_extras(analysis->arena));
}

static FindingLocation location_of(const StackAnalysis *analysis, size_t unit,
                                   size_t statement) {
    const Program *program = analysis->program;
    return program_location(program, program_site(program, unit, statement));
}

/* The functions from the root of the context's first call chain down to it. */
static Vec call_chain(StackAnalysis *analysis, const Context *context) {
    Vec reversed;
    vec_init(&reversed, analysis->arena, sizeof(Str));
    bool *seen = arena_alloc(analysis->arena, analysis->contexts.count + 1);
    for (const Context *c = context; c != nullptr && !seen[c->id];
         c = c->has_caller ? c->caller.caller : nullptr) {
        seen[c->id] = true;
        *(Str *)vec_push(&reversed) = c->function->name;
    }
    Vec chain;
    vec_init(&chain, analysis->arena, sizeof(Str));
    for (size_t i = reversed.count; i-- > 0;) {
        *(Str *)vec_push(&chain) = *(Str *)vec_at(&reversed, i);
    }
    return chain;
}

/* The call where the misalignment came in: going up the first call chain while the entry
   is not the correct one. */
static FindingLocation misalignment_origin(StackAnalysis *analysis, const Context *context,
                                           size_t unit, size_t call) {
    bool *seen = arena_alloc(analysis->arena, analysis->contexts.count + 1);
    while (context->entry != CORRECT_ENTRY && context->has_caller && !seen[context->id]) {
        seen[context->id] = true;
        unit = context->caller.unit;
        call = context->caller.statement;
        context = context->caller.caller;
    }
    return location_of(analysis, unit, call);
}

/* STK001 with the call chain (ending in `callee`) and the origin. */
static void report_misaligned(StackAnalysis *analysis, size_t unit, size_t statement,
                              Str message, const Context *context, Str callee) {
    Extras extras = no_extras(analysis->arena);
    extras.chain = call_chain(analysis, context);
    *(Str *)vec_push(&extras.chain) = callee;
    extras.has_origin = true;
    extras.origin = misalignment_origin(analysis, context, unit, statement);
    report(analysis, "STK001", unit, statement, message, context, extras);
}

static void report_inconclusive(StackAnalysis *analysis, const Context *context, size_t unit,
                                size_t statement, const State *state, Str message) {
    Extras extras = no_extras(analysis->arena);
    if (state->cause != PROGRAM_NONE) {
        Str why = analysis->causes[unit][state->cause];
        if (why.length == 0) {
            why = STR_LIT("rsp realinhado sem restaurar a profundidade");
        }
        message = str_format(analysis->arena, "%.*s (%.*s)", STR_PRINT(message), STR_PRINT(why));
        *(FindingLocation *)vec_push(&extras.related) = location_of(analysis, unit,
                                                                    state->cause);
    }
    message = str_format(analysis->arena, "analise de pilha inconclusiva: %.*s",
                         STR_PRINT(message));
    report(analysis, "STK006", unit, statement, message, context, extras);
}

/* ------------------------------------------------------------------ contexts */

static bool same_call(CallSite a, CallSite b) {
    return a.caller == b.caller && a.unit == b.unit && a.statement == b.statement;
}

static void enter(StackAnalysis *analysis, const Function *function, int entry,
                  const CallSite *caller) {
    Context **slot = &analysis->by_function[function->index * 16 + (size_t)entry];
    Context *context = *slot;
    if (context == nullptr) {
        context = arena_alloc(analysis->arena, sizeof(Context));
        context->id = analysis->contexts.count;
        context->function = function;
        context->entry = entry;
        context->has_caller = caller != nullptr;
        if (caller != nullptr) {
            context->caller = *caller;
        }
        vec_init(&context->more_callers, analysis->arena, sizeof(CallSite));
        *slot = context;
        *(Context **)vec_push(&analysis->contexts) = context;
        *(Context **)vec_push(&analysis->queue) = context;
        return;
    }
    if (caller == nullptr || (context->has_caller && same_call(*caller, context->caller))) {
        return;
    }
    for (size_t i = 0; i < context->more_callers.count; i++) {
        if (same_call(*caller, *(CallSite *)vec_at(&context->more_callers, i))) {
            return;
        }
    }
    *(CallSite *)vec_push(&context->more_callers) = *caller;
}

/* How many distinct call chains (from a root) reach `context`, up to `limit`. The count of
   a context is remembered the first time it is computed, whatever path led to it, as the
   Python version did. */
static int count_chains(const Context *context, bool *on_path, int *memo, int limit) {
    if (memo[context->id] > 0) {
        return memo[context->id];
    }
    size_t caller_count = (context->has_caller ? 1 : 0) + context->more_callers.count;
    int count = caller_count == 0 ? 1 : 0;
    for (size_t i = 0; i < caller_count && count < limit; i++) {
        const CallSite *call = context->has_caller
                                   ? (i == 0 ? &context->caller
                                             : vec_at(&context->more_callers, i - 1))
                                   : vec_at(&context->more_callers, i);
        if (!on_path[call->caller->id]) {
            on_path[call->caller->id] = true;
            count += count_chains(call->caller, on_path, memo, limit);
            on_path[call->caller->id] = false;
        }
    }
    memo[context->id] = count > 1 ? count : 1;
    return memo[context->id];
}

static int chain_count(StackAnalysis *analysis, const Context *context) {
    size_t count = analysis->contexts.count + 1;
    bool *on_path = arena_alloc(analysis->arena, count);
    int *memo = arena_alloc(analysis->arena, count * sizeof(int));
    on_path[context->id] = true;
    return count_chains(context, on_path, memo, 100);
}

/* ------------------------------------------------------------------ checks */

/* MEM008: an aligned SIMD access to [rsp + k] or [rbp + k] whose address is known not to be
   aligned. */
static void check_simd_alignment(StackAnalysis *analysis, const Context *context, size_t unit,
                                 size_t statement, const NasmOperation *instruction,
                                 const State *state) {
    int need = access_simd_alignment(instruction);
    if (need == 0) {
        return;
    }
    const NasmMemory *memory = nullptr;
    for (size_t k = 0; k < instruction->operand_count && memory == nullptr; k++) {
        if (instruction->operands[k].kind == NASM_OPERAND_MEMORY) {
            memory = &instruction->operands[k].memory;
        }
    }
    int base = memory != nullptr ? register_family(memory->base) : REG_NONE;
    if (memory == nullptr || memory->index != nullptr || (base != REG_RSP && base != REG_RBP)) {
        return;
    }
    int alignment = base == REG_RSP ? state->alignment
                    : state->has_frame ? state->frame_alignment : UNKNOWN_ALIGNMENT;
    int64_t displacement;
    if (!displacement_value(analysis, unit, memory, &displacement)) {
        alignment = UNKNOWN_ALIGNMENT;
    }
    if (alignment == UNKNOWN_ALIGNMENT || modulo_16(alignment + displacement) == 0) {
        return;
    }
    Str message = str_format(analysis->arena,
                             "%.*s exige endereco alinhado a %d bytes, mas o endereco e "
                             "%lld mod 16",
                             STR_PRINT(instruction->word), need,
                             (long long)modulo_16(alignment + displacement));
    report_plain(analysis, "MEM008", unit, statement, message, context);
}

/* STK007 and STK008: a write through [rsp + k] or [rbp + k] over the saved return address,
   or below the stack pointer (out of the red zone, which SysV leaf functions may use). */
static void check_return_address_write(StackAnalysis *analysis, const Context *context,
                                       size_t unit, size_t statement,
                                       const NasmOperation *instruction, const State *state) {
    if (instruction->operand_count == 0 || !access_writes_memory(instruction, 0)) {
        return;
    }
    const NasmOperand *destination = &instruction->operands[0];
    if (destination->kind != NASM_OPERAND_MEMORY || destination->memory.index != nullptr
        || destination->memory.base == nullptr) {
        return;
    }
    int base = register_family(destination->memory.base);
    Depth depth;
    const char *base_name;
    if (base == REG_RSP) {
        depth = state->depth;
        base_name = "rsp";
    } else if (base == REG_RBP && state->has_frame) {
        depth = state->frame_depth;
        base_name = "rbp";
    } else {
        return;
    }
    int width = access_width(instruction, destination);
    int64_t displacement;
    if (!depth.is_known || width <= 0
        || !displacement_value(analysis, unit, &destination->memory, &displacement)) {
        return;
    }
    /* `depth` bytes below the entry RSP: [rsp + k] is at entry RSP + k - depth. */
    int64_t start = displacement - depth.bytes;
    int64_t end = start + width;
    bool may_use_red_zone = analysis->program->project->internal_abi == &ABI_SYSV
                            && analysis->is_leaf[context->function->index];
    int64_t red_zone = may_use_red_zone ? SYSV_RED_ZONE : 0;
    if (start < -depth.bytes - red_zone) {
        int64_t below = -depth.bytes - red_zone - start;
        Str message = str_format(analysis->arena,
                                 "escrita de %d byte(s) em [%s%+lld]: %lld byte(s) abaixo de RSP "
                                 "(fora da area reservada%s); a funcao reservou %lld byte(s)",
                                 width, base_name, (long long)displacement,
                                 (long long)(below < width ? below : width),
                                 red_zone > 0 ? " e da red zone" : "", (long long)depth.bytes);
        report_plain(analysis, "STK008", unit, statement, message, context);
    }
    if (start >= 8 || end <= 0) {
        return;
    }
    int64_t overlap = (end < 8 ? end : 8) - (start > 0 ? start : 0);
    Str message = str_format(analysis->arena,
                             "escrita de %d byte(s) em [%s%+lld] sobrepoe %lld byte(s) do "
                             "endereco de retorno salvo (profundidade da pilha: %lld byte(s))",
                             width, base_name, (long long)displacement, (long long)overlap,
                             (long long)depth.bytes);
    report_plain(analysis, "STK007", unit, statement, message, context);
}

/* STK004: a jump to a label that belongs to another function. */
static void check_jump_into_other(StackAnalysis *analysis, const Context *context, size_t unit,
                                  size_t statement, const Target *target) {
    const Program *program = analysis->program;
    if (target->kind != TARGET_LABEL) {
        return;
    }
    size_t label = program_code_label(program, target->unit, target->name);
    if (label == PROGRAM_NONE) {
        return;
    }
    const Function *target_owner = program_owner(program, target->unit, label);
    const Function *source_owner = program_owner(program, unit, statement);
    if (target_owner == nullptr || source_owner == nullptr || target_owner == source_owner) {
        return;
    }
    Extras extras = no_extras(analysis->arena);
    extras.subject = target->name;
    Str message = str_format(analysis->arena, "salto de %.*s para %.*s, que pertence a %.*s",
                             STR_PRINT(source_owner->name), STR_PRINT(target->name),
                             STR_PRINT(target_owner->name));
    report(analysis, "STK004", unit, statement, message, context, extras);
}

/* ------------------------------------------------------------------ steps */

static void note_lucky_call(StackAnalysis *analysis, Context *context, size_t unit,
                            size_t statement) {
    Lucky *lucky = nullptr;
    for (size_t i = 0; i < analysis->lucky.count && lucky == nullptr; i++) {
        Lucky *candidate = vec_at(&analysis->lucky, i);
        if (candidate->function == context->function) {
            lucky = candidate;
        }
    }
    if (lucky == nullptr) {
        lucky = vec_push(&analysis->lucky);
        lucky->function = context->function;
        lucky->first = context;
        vec_init(&lucky->calls, analysis->arena, sizeof(CallSite));
        vec_init(&lucky->entries, analysis->arena, sizeof(CallSite));
    }
    CallSite call = { nullptr, unit, statement };
    Vec *sets[2] = { &lucky->calls, &lucky->entries };
    CallSite sites[2] = { call, { nullptr, context->caller.unit, context->caller.statement } };
    for (int s = 0; s < (context->has_caller ? 2 : 1); s++) {
        bool is_known = false;
        for (size_t i = 0; i < sets[s]->count && !is_known; i++) {
            is_known = same_call(sites[s], *(CallSite *)vec_at(sets[s], i));
        }
        if (!is_known) {
            *(CallSite *)vec_push(sets[s]) = sites[s];
        }
    }
}

static void note_misaligned_call(StackAnalysis *analysis, Context *context, size_t unit,
                                 size_t statement) {
    MisalignedCall *call = nullptr;
    for (size_t i = 0; i < analysis->misaligned.count && call == nullptr; i++) {
        MisalignedCall *candidate = vec_at(&analysis->misaligned, i);
        if (candidate->unit == unit && candidate->statement == statement) {
            call = candidate;
        }
    }
    if (call == nullptr) {
        call = vec_push(&analysis->misaligned);
        call->unit = unit;
        call->statement = statement;
        vec_init(&call->contexts, analysis->arena, sizeof(Context *));
    }
    *(Context **)vec_push(&call->contexts) = context;
}

static void step_call(StackAnalysis *analysis, Context *context, size_t unit, size_t statement,
                      const NasmOperation *instruction, const State *state) {
    const Program *program = analysis->program;
    Target target = program_target(program, unit, instruction);
    bool is_internal = target.kind == TARGET_FUNCTION || target.kind == TARGET_LABEL;
    const Abi *abi = project_abi_of(program->project, target.name, is_internal);
    Str name = target.name.length > 0 ? target.name : STR_LIT("(destino indireto)");
    if (state->alignment == UNKNOWN_ALIGNMENT) {
        Str message = str_format(analysis->arena,
                                 "call para %.*s com alinhamento de RSP desconhecido",
                                 STR_PRINT(name));
        report_inconclusive(analysis, context, unit, statement, state, message);
        return;
    }
    int alignment = state->alignment;
    if ((target.kind == TARGET_EXTERNAL || target.kind == TARGET_INDIRECT) && alignment != 0) {
        Str message = str_format(analysis->arena, "call para %.*s com RSP desalinhado (%d mod 16)",
                                 STR_PRINT(name), alignment);
        report_misaligned(analysis, unit, statement, message, context, name);
        note_misaligned_call(analysis, context, unit, statement);
    }
    if (alignment == 0 && context->entry != CORRECT_ENTRY) {
        note_lucky_call(analysis, context, unit, statement);
    }
    if (abi == &ABI_WIN64 && state->shadow->reserved < 32) {
        Str message = str_format(analysis->arena,
                                 "call Win64 para %.*s com %lld bytes de shadow space (minimo 32)",
                                 STR_PRINT(name), (long long)state->shadow->reserved);
        report_plain(analysis, "STK005", unit, statement, message, context);
    }
    CallSite call = { context, unit, statement };
    int callee_entry = (int)modulo_16(alignment - 8);
    if (target.kind == TARGET_FUNCTION) {
        enter(analysis, target.function, callee_entry, &call);
    } else if (target.kind == TARGET_LABEL && target.statement != PROGRAM_NONE) {
        /* Every call target is a function; a label here would be a call into the middle. */
        const Function *owner = program_owner(program, target.unit, target.statement);
        if (owner != nullptr) {
            enter(analysis, owner, callee_entry, &call);
        }
    }
}

/* The successors of a jump (and their states, all equal to `state`): returns how many. */
static int step_jump(StackAnalysis *analysis, Context *context, size_t unit, size_t statement,
                     const NasmOperation *instruction, const State *state, size_t next,
                     size_t successors[2]) {
    const Program *program = analysis->program;
    Str m = instruction->word;
    bool is_jmp = str_equal(m, STR_LIT("jmp"));
    Target target = program_target(program, unit, instruction);
    int count = 0;
    if (!is_jmp && next != PROGRAM_NONE) {
        successors[count++] = next;
    }
    check_jump_into_other(analysis, context, unit, statement, &target);

    if (target.kind == TARGET_INDIRECT) {
        const NasmOperand *first = instruction->operand_count > 0 ? &instruction->operands[0]
                                                                  : nullptr;
        bool is_table = first != nullptr && first->kind == NASM_OPERAND_MEMORY
                        && first->memory.index != nullptr;
        if (is_jmp && !is_table && state->depth.is_known && state->depth.bytes == 0) {
            /* A tail call through a pointer (jmp rax, jmp [ptr]): checked as an external call. */
            if (state->alignment != UNKNOWN_ALIGNMENT && state->alignment != CORRECT_ENTRY) {
                report_misaligned(analysis, unit, statement,
                                  STR_LIT("tail call indireto com RSP desalinhado"), context,
                                  STR_LIT("(destino indireto)"));
            }
            return count;
        }
        report_plain(analysis, "STK006", unit, statement,
                     STR_LIT("salto indireto (tabela de saltos ou ponteiro com pilha nao vazia): "
                             "destino desconhecido"),
                     context);
        return count;
    }
    bool is_tail_call = target.kind == TARGET_EXTERNAL
                        || (target.kind == TARGET_FUNCTION && is_jmp
                            && target.function != context->function);
    if (is_tail_call) {
        if (!state->depth.is_known) {
            report_inconclusive(analysis, context, unit, statement, state,
                                STR_LIT("tail call com profundidade de pilha desconhecida"));
        } else if (state->depth.bytes != 0) {
            Str message = str_format(analysis->arena, "tail call com %lld bytes ainda empilhados",
                                     (long long)state->depth.bytes);
            report_plain(analysis, "STK003", unit, statement, message, context);
        } else if (state->alignment != UNKNOWN_ALIGNMENT && target.kind == TARGET_FUNCTION) {
            CallSite call = { context, unit, statement };
            enter(analysis, target.function, state->alignment, &call);
        } else if (state->alignment != UNKNOWN_ALIGNMENT && target.kind == TARGET_EXTERNAL
                   && state->alignment != CORRECT_ENTRY) {
            Str message = str_format(analysis->arena, "tail call para %.*s com RSP desalinhado",
                                     STR_PRINT(target.name));
            report_misaligned(analysis, unit, statement, message, context, target.name);
        }
        return count;
    }
    if (target.statement != PROGRAM_NONE) {
        successors[count++] = target.statement;
    }
    return count;
}

/* The state after an instruction that makes the stack unknown, for a reason reported only
   where the value matters (call, ret, tail call). */
static State unknown(StackAnalysis *analysis, size_t unit, size_t statement, State state,
                     Str why) {
    analysis->causes[unit][statement] = why;
    state.depth = UNKNOWN_DEPTH;
    state.alignment = UNKNOWN_ALIGNMENT;
    state.cause = statement;
    return state;
}

/* The state after an instruction that writes rsp. */
static State step_rsp_write(StackAnalysis *analysis, size_t unit, size_t statement,
                            const NasmOperation *instruction, State state) {
    Arena *arena = analysis->arena;
    Str m = instruction->word;
    const NasmOperand *source = instruction->operand_count > 1 ? &instruction->operands[1]
                                                               : nullptr;
    int64_t n;
    if (str_equal(m, STR_LIT("sub")) || str_equal(m, STR_LIT("add"))) {
        if (!immediate_value(analysis, unit, source, &n)) {
            return unknown(analysis, unit, statement, state,
                           str_format(arena, "%.*s rsp com valor nao constante", STR_PRINT(m)));
        }
        return reserve(arena, state, str_equal(m, STR_LIT("sub")) ? n : -n);
    }
    if (str_equal(m, STR_LIT("and"))) {
        /* and rsp, -16 (or another power of two of at least 16) realigns: the alignment is
           known, the depth no longer. */
        bool is_alignment_mask = immediate_value(analysis, unit, source, &n) && n < 0
                                 && ((-n) & (-n - 1)) == 0 && -n >= 16;
        if (is_alignment_mask) {
            state.depth = UNKNOWN_DEPTH;
            state.alignment = 0;
            state.cause = statement;
            return state;
        }
        return unknown(analysis, unit, statement, state,
                       STR_LIT("and rsp com mascara desconhecida"));
    }
    if (str_equal(m, STR_LIT("mov")) && is_register(source, REG_RBP)) {
        if (!state.has_frame) {
            return unknown(analysis, unit, statement, state,
                           STR_LIT("mov rsp, rbp sem 'mov rbp, rsp' rastreavel"));
        }
        return restore_frame(arena, state);
    }
    if (str_equal(m, STR_LIT("lea")) && source != nullptr && source->kind == NASM_OPERAND_MEMORY
        && source->memory.index == nullptr && source->memory.base != nullptr) {
        int64_t k;
        if (!displacement_value(analysis, unit, &source->memory, &k)) {
            return unknown(analysis, unit, statement, state,
                           STR_LIT("lea rsp com deslocamento nao constante"));
        }
        int base = register_family(source->memory.base);
        if (base == REG_RSP) {
            return reserve(arena, state, -k);
        }
        if (base == REG_RBP && state.has_frame && state.frame_depth.is_known
            && state.frame_alignment != UNKNOWN_ALIGNMENT) {
            state.depth = (Depth){ true, state.frame_depth.bytes - k };
            state.alignment = (int)modulo_16(state.frame_alignment + k);
            state.cause = PROGRAM_NONE;
            return state;
        }
    }
    if (str_equal(m, STR_LIT("cmp")) || str_equal(m, STR_LIT("test"))) {
        return state;
    }
    return unknown(analysis, unit, statement, state,
                   str_format(arena, "%.*s altera rsp de forma nao rastreavel", STR_PRINT(m)));
}

/* The state after an instruction other than call, jump, ret and stop. */
static State step_other(StackAnalysis *analysis, size_t unit, size_t statement,
                        const NasmOperation *instruction, State state) {
    Arena *arena = analysis->arena;
    Str m = instruction->word;
    const NasmOperand *first = instruction->operand_count > 0 ? &instruction->operands[0]
                                                              : nullptr;
    bool is_16_bit_register = first != nullptr && first->kind == NASM_OPERAND_REGISTER
                              && first->reg.width == 16;
    if (str_equal(m, STR_LIT("push"))) {
        bool is_word = is_16_bit_register
                       || (first != nullptr && first->kind == NASM_OPERAND_IMMEDIATE
                           && first->size == 2);
        return push(arena, state, is_word ? 2 : 8);
    }
    if (str_equal(m, STR_LIT("pop"))) {
        State after = push(arena, state, is_16_bit_register ? -2 : -8);
        if (is_register(first, REG_RBP)) {
            after.has_frame = false;
        }
        if (is_register(first, REG_RSP)) {
            after = unknown(analysis, unit, statement, state, STR_LIT("pop rsp"));
        }
        return after;
    }
    if (str_equal(m, STR_LIT("pushf")) || str_equal(m, STR_LIT("pushfq"))) {
        return push(arena, state, 8);
    }
    if (str_equal(m, STR_LIT("popf")) || str_equal(m, STR_LIT("popfq"))) {
        return push(arena, state, -8);
    }
    if (str_equal(m, STR_LIT("leave"))) {
        if (!state.has_frame) {
            return unknown(analysis, unit, statement, state,
                           STR_LIT("leave sem 'mov rbp, rsp' rastreavel"));
        }
        State after = restore_frame(arena, state);
        after.has_frame = false;
        return push(arena, after, -8);
    }
    if (str_equal(m, STR_LIT("enter"))) {
        int64_t size;
        bool is_constant = immediate_value(analysis, unit, first, &size);
        State after = push(arena, state, 8);
        save_frame(&after);
        after.cause = PROGRAM_NONE;
        if (!is_constant) {
            return unknown(analysis, unit, statement, state,
                           STR_LIT("enter com tamanho nao constante"));
        }
        return reserve(arena, after, size);
    }
    if (is_register(first, REG_RSP)) {
        return step_rsp_write(analysis, unit, statement, instruction, state);
    }
    bool writes_rbp = is_register(first, REG_RBP) && !str_equal(m, STR_LIT("cmp"))
                      && !str_equal(m, STR_LIT("test")) && !str_equal(m, STR_LIT("push"));
    if (writes_rbp) {
        const NasmOperand *source = instruction->operand_count > 1 ? &instruction->operands[1]
                                                                   : nullptr;
        if (str_equal(m, STR_LIT("mov")) && is_register(source, REG_RSP)) {
            save_frame(&state);
        } else {
            state.has_frame = false;
        }
    }
    return state;
}

/* ------------------------------------------------------------------ walking a context */

typedef struct {
    size_t statement;
    State state;
} WorkItem;

/* Contexts that reach an instruction with different depths leave it unknown. */
static void record_depth(StackDepth *recorded, Depth depth) {
    if (!recorded->is_reached) {
        *recorded = (StackDepth){ true, depth.is_known, depth.bytes };
    } else if (recorded->is_known != depth.is_known
               || (depth.is_known && recorded->bytes != depth.bytes)) {
        recorded->is_known = false;
    }
}

static void analyze(StackAnalysis *analysis, Context *context) {
    const Program *program = analysis->program;
    const Function *function = context->function;
    if (function->entry == PROGRAM_NONE) {
        return;
    }
    size_t unit = function->unit;
    Arena *arena = analysis->arena;
    size_t count = program_unit(program, unit)->table->statements.count;
    State *seen = arena_alloc(arena, count * sizeof(State) + 1);
    bool *is_seen = arena_alloc(arena, count + 1);

    Vec work;                   /* WorkItem, taken from `taken` on (first in, first out) */
    vec_init(&work, arena, sizeof(WorkItem));
    *(WorkItem *)vec_push(&work) = (WorkItem){
        function->entry,
        { .depth = { true, 0 }, .alignment = context->entry,
          .shadow = new_shadow(arena, 0, nullptr), .cause = PROGRAM_NONE },
    };
    for (size_t taken = 0; taken < work.count; taken++) {
        WorkItem item = *(WorkItem *)vec_at(&work, taken);
        size_t i = item.statement;
        State state = item.state;
        if (is_seen[i]) {
            Depth old = seen[i].depth;
            if (old.is_known && state.depth.is_known && old.bytes != state.depth.bytes) {
                Str message = str_format(arena, "caminhos chegam aqui com profundidades de pilha "
                                                "diferentes (%lld e %lld bytes)",
                                         (long long)old.bytes, (long long)state.depth.bytes);
                report_plain(analysis, "STK003", unit, i, message, context);
            }
            continue;
        }
        is_seen[i] = true;
        seen[i] = state;
        record_depth(&analysis->depths[unit][i], state.depth);

        const NasmOperation *instruction = program_instruction(program, unit, i);
        check_simd_alignment(analysis, context, unit, i, instruction, &state);
        check_return_address_write(analysis, context, unit, i, instruction, &state);

        Str m = instruction->word;
        size_t next = program_next_instruction(program, unit, i);
        if (mnemonic_is_return(m)) {
            if (state.depth.is_known && state.depth.bytes != 0 && !str_equal(m, STR_LIT("iretq"))) {
                Str message = str_format(arena, "ret com %lld bytes ainda empilhados",
                                         (long long)state.depth.bytes);
                report_plain(analysis, "STK003", unit, i, message, context);
            } else if (!state.depth.is_known) {
                report_inconclusive(analysis, context, unit, i, &state,
                                    STR_LIT("ret com profundidade de pilha desconhecida"));
            }
            continue;
        }
        if (mnemonic_is_stop(m)) {
            continue;
        }
        if (str_equal(m, STR_LIT("call"))) {
            step_call(analysis, context, unit, i, instruction, &state);
            if (next != PROGRAM_NONE) {
                *(WorkItem *)vec_push(&work) = (WorkItem){ next, state };
            }
            continue;
        }
        if (str_equal(m, STR_LIT("jmp")) || mnemonic_is_conditional_jump(m)) {
            size_t successors[2];
            int successor_count = step_jump(analysis, context, unit, i, instruction, &state, next,
                                            successors);
            for (int s = 0; s < successor_count; s++) {
                *(WorkItem *)vec_push(&work) = (WorkItem){ successors[s], state };
            }
            continue;
        }
        State after = step_other(analysis, unit, i, instruction, state);
        if (next != PROGRAM_NONE) {
            *(WorkItem *)vec_push(&work) = (WorkItem){ next, after };
        }
    }
}

static void drain(StackAnalysis *analysis) {
    while (analysis->next < analysis->queue.count) {
        analyze(analysis, *(Context **)vec_at(&analysis->queue, analysis->next++));
    }
}

/* ------------------------------------------------------------------ STK002 and the end */

static int compare_sites(const void *a, const void *b) {
    const CallSite *x = a;
    const CallSite *y = b;
    if (x->unit != y->unit) {
        return x->unit < y->unit ? -1 : 1;
    }
    return x->statement < y->statement ? -1 : x->statement > y->statement;
}

/* One STK002 per function, at its first call aligned by luck. */
static void report_lucky(StackAnalysis *analysis) {
    for (size_t l = 0; l < analysis->lucky.count; l++) {
        Lucky *lucky = vec_at(&analysis->lucky, l);
        qsort(lucky->calls.items, lucky->calls.count, sizeof(CallSite), compare_sites);
        qsort(lucky->entries.items, lucky->entries.count, sizeof(CallSite), compare_sites);
        Extras extras = no_extras(analysis->arena);
        for (size_t i = 0; i < lucky->entries.count; i++) {
            const CallSite *site = vec_at(&lucky->entries, i);
            *(FindingLocation *)vec_push(&extras.related) = location_of(analysis, site->unit,
                                                                        site->statement);
        }
        for (size_t i = 1; i < lucky->calls.count; i++) {
            const CallSite *site = vec_at(&lucky->calls, i);
            *(FindingLocation *)vec_push(&extras.related) = location_of(analysis, site->unit,
                                                                        site->statement);
        }
        extras.chain = call_chain(analysis, lucky->first);
        size_t n = lucky->calls.count;
        Str what = n == 1 ? STR_LIT("call alinhado")
                          : str_format(analysis->arena, "%zu calls alinhados", n);
        Str message = str_format(analysis->arena,
                                 "%.*s por acaso: %.*s entra desalinhado (e=%d) e o ajuste local "
                                 "compensa; corrija a entrada (o call em 'related') e o ajuste "
                                 "local juntos",
                                 STR_PRINT(what), STR_PRINT(lucky->function->name),
                                 lucky->first->entry);
        const CallSite *first = vec_at(&lucky->calls, 0);
        report(analysis, "STK002", first->unit, first->statement, message, lucky->first, extras);
    }
}

/* A misaligned external call reached by several call chains says how many. */
static void count_misaligned_chains(StackAnalysis *analysis) {
    for (size_t m = 0; m < analysis->misaligned.count; m++) {
        const MisalignedCall *call = vec_at(&analysis->misaligned, m);
        int total = 0;
        bool *counted = arena_alloc(analysis->arena, analysis->contexts.count + 1);
        for (size_t c = 0; c < call->contexts.count; c++) {
            const Context *context = *(Context **)vec_at(&call->contexts, c);
            if (!counted[context->id]) {
                counted[context->id] = true;
                total += chain_count(analysis, context);
            }
        }
        Finding *finding = finding_list_find(&analysis->findings, "STK001",
                                             location_of(analysis, call->unit, call->statement),
                                             (Str){ 0 });
        if (finding != nullptr && total > 1) {
            finding->message = str_format(analysis->arena,
                                          "%.*s (e mais %d cadeia(s) de chamada chegam aqui "
                                          "desalinhadas)",
                                          STR_PRINT(finding->message), total - 1);
        }
    }
}

static int compare_functions(const void *a, const void *b) {
    const Function *x = *(Function *const *)a;
    const Function *y = *(Function *const *)b;
    if (x->unit != y->unit) {
        return x->unit < y->unit ? -1 : 1;
    }
    return x->label < y->label ? -1 : x->label > y->label;
}

static bool has_context(const StackAnalysis *analysis, const Function *function) {
    for (size_t e = 0; e < 16; e++) {
        if (analysis->by_function[function->index * 16 + e] != nullptr) {
            return true;
        }
    }
    return false;
}

static void find_leaves(StackAnalysis *analysis) {
    const Program *program = analysis->program;
    for (size_t f = 0; f < program->functions.count; f++) {
        analysis->is_leaf[f] = true;
    }
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                size_t i = *(size_t *)vec_at(order, k);
                const NasmOperation *op = program_instruction(program, u, i);
                const Function *owner = program_owner(program, u, i);
                if (op != nullptr && str_equal(op->word, STR_LIT("call")) && owner != nullptr) {
                    analysis->is_leaf[owner->index] = false;
                }
            }
        }
    }
}

StackModel stack_analyze(const Program *program) {
    Arena *arena = program->arena;
    size_t function_count = program->functions.count;
    StackAnalysis analysis = { .program = program, .arena = arena };
    finding_list_init(&analysis.findings, arena);
    vec_init(&analysis.contexts, arena, sizeof(Context *));
    vec_init(&analysis.queue, arena, sizeof(Context *));
    vec_init(&analysis.lucky, arena, sizeof(Lucky));
    vec_init(&analysis.misaligned, arena, sizeof(MisalignedCall));
    analysis.by_function = arena_alloc(arena, function_count * 16 * sizeof(Context *) + 1);
    analysis.is_leaf = arena_alloc(arena, function_count + 1);
    analysis.causes = arena_alloc(arena, program->units.count * sizeof(Str *) + 1);
    analysis.depths = arena_alloc(arena, program->units.count * sizeof(StackDepth *) + 1);
    for (size_t u = 0; u < program->units.count; u++) {
        size_t count = program_unit(program, u)->table->statements.count;
        analysis.causes[u] = arena_alloc(arena, count * sizeof(Str) + 1);
        analysis.depths[u] = arena_alloc(arena, count * sizeof(StackDepth) + 1);
    }
    find_leaves(&analysis);

    for (size_t f = 0; f < function_count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->reasons & FUNCTION_ENTRY) {
            enter(&analysis, function, CORRECT_ENTRY, nullptr);
        }
    }
    drain(&analysis);
    const Function **ordered = arena_alloc(arena, function_count * sizeof(Function *) + 1);
    for (size_t f = 0; f < function_count; f++) {
        ordered[f] = *(Function **)vec_at(&program->functions, f);
    }
    qsort(ordered, function_count, sizeof(Function *), compare_functions);
    for (size_t f = 0; f < function_count; f++) {
        if (!has_context(&analysis, ordered[f])) {
            enter(&analysis, ordered[f], CORRECT_ENTRY, nullptr);
            drain(&analysis);
        }
    }
    report_lucky(&analysis);
    count_misaligned_chains(&analysis);
    return (StackModel){ analysis.findings, analysis.depths };
}

FindingList stack_check(const Program *program) {
    return stack_analyze(program).findings;
}
