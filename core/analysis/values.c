/*
 * analysis/values.c — register values to a fixed point, then the rules.
 *
 * A state is never changed once made: a step copies it. The states of one function live in
 * an arena of the function's own, freed when the function is analyzed again in the next
 * round of the fixed point, so memory stays bounded by one round.
 *
 * The Python version kept registers in dicts, where "no entry" and "unknown" are different
 * states (a register never written, such as xmm20, has no entry). VAL_ABSENT keeps that
 * difference, because it decides when two states are equal and so when the walk stops.
 */
#include "analysis/values.h"

#include <stdlib.h>
#include <string.h>

#include "analysis/access.h"
#include "analysis/effects.h"
#include "analysis/mnemonics.h"

constexpr int MAX_ROUNDS = 30;
constexpr int MAX_REVISITS = 50;
constexpr size_t RESULT_ARENA_BLOCK = 64 * 1024;

typedef struct {
    size_t unit;
    size_t statement;           /* PROGRAM_NONE: no site */
} Site;

static const Site NO_SITE = { PROGRAM_NONE, PROGRAM_NONE };

typedef enum : uint8_t {
    VAL_ABSENT,                 /* the register was never set on this path */
    VAL_ENTRY,                  /* its value at the function's entry */
    VAL_IMM,                    /* a constant */
    VAL_ADDR,                   /* the address of a symbol */
    VAL_LOAD,                   /* the contents of a symbol */
    VAL_RET,                    /* the result of a call */
    VAL_OUT,                    /* left by a project function on purpose */
    VAL_CLOB,                   /* garbage left by a call */
    VAL_UNK,
} ValKind;

typedef struct {
    ValKind kind;
    uint8_t bits;               /* VAL_RET copied to a narrower register keeps its low bits */
    int8_t family;              /* VAL_ENTRY, VAL_OUT: the register */
    int64_t number;             /* VAL_IMM */
    size_t symbol_unit;         /* VAL_ADDR, VAL_LOAD: the defining unit, or PROGRAM_NONE */
    Str name;                   /* the symbol, or the callee (empty: an indirect call) */
    Site site;                  /* where it was made */
} Val;

/* An entry of a dict of sites: present or not. */
typedef struct {
    bool is_present;
    Site site;                  /* NO_SITE stands for None */
} SiteEntry;

typedef struct {
    int64_t depth;              /* the push depth the slot was saved at */
    Val value;
} Slot;

typedef struct {
    bool is_known;
    int64_t bytes;
} Depth;

typedef struct {
    Val regs[REG_FAMILY_COUNT];
    SiteEntry defs[REG_FAMILY_COUNT];       /* where each register was last set */
    SiteEntry first[REG_FAMILY_COUNT];      /* callee-saved: where first changed */
    Slot *slots;                            /* sorted by depth */
    size_t slot_count;
    Depth depth;
    Depth frame_depth;                      /* saved by `mov rbp, rsp` */
} RegState;

typedef struct {
    RegSet destroyed;
    RegSet outputs;
} CalleeEffect;

typedef struct {
    size_t statement;
    const RegState *state;
} StateAt;

typedef struct {
    bool is_analyzed;
    Arena arena;                /* everything below */
    const RegState **states;    /* [statement]: the state before it, or nullptr */
    Vec order;                  /* size_t: statements in the order they got a state */
    Vec returns;                /* StateAt */
    bool converged;             /* false: the visit limit was hit, its findings are skipped */
} FunctionResult;

typedef struct {
    const Program *program;
    const Prototypes *prototypes;
    Arena *arena;
    const Function **functions;             /* by (unit, label) */
    size_t function_count;
    FunctionResult *results;                /* [function index] */
    bool *has_effect;                       /* [function index] */
    CalleeEffect *effects;                  /* [function index] */
    bool *is_unconverged;                   /* [function index] */
    Map content;                            /* symbol key -> CType *: what a symbol holds */
    const CType *(*inherited)[REG_FAMILY_COUNT];    /* [function index][register] */
    bool *has_result_use;                   /* [function index] */
    Site *result_use;                       /* [function index]: a caller that reads rax */
    Vec result_use_order;                   /* const Function * */
    const Abi *abi;                         /* of the function being analyzed */
} Values;

/* ------------------------------------------------------------------ values */

static Val unknown_val(void) {
    return (Val){ .kind = VAL_UNK, .bits = 64, .symbol_unit = PROGRAM_NONE, .site = NO_SITE };
}

static Val make_val(ValKind kind, Site site) {
    Val val = unknown_val();
    val.kind = kind;
    val.site = site;
    return val;
}

static Val entry_val(int family) {
    Val val = make_val(VAL_ENTRY, NO_SITE);
    val.family = (int8_t)family;
    return val;
}

static bool same_site(Site a, Site b) {
    return a.unit == b.unit && a.statement == b.statement;
}

static bool has_site(Site site) {
    return site.statement != PROGRAM_NONE;
}

static int compare_site(Site a, Site b) {
    if (a.unit != b.unit) {
        return a.unit < b.unit ? -1 : 1;
    }
    return a.statement < b.statement ? -1 : a.statement > b.statement;
}

static bool val_equal(const Val *a, const Val *b) {
    return a->kind == b->kind && a->bits == b->bits && a->family == b->family
           && a->number == b->number && a->symbol_unit == b->symbol_unit
           && str_equal(a->name, b->name) && same_site(a->site, b->site);
}

static bool is_entry_of(const Val *val, int family) {
    Val entry = entry_val(family);
    return val_equal(val, &entry);
}

/* The value of a register, unknown when never set. */
static Val reg_value(const RegState *state, int family) {
    if (family == REG_NONE || state->regs[family].kind == VAL_ABSENT) {
        return unknown_val();
    }
    return state->regs[family];
}

static Val join_val(Val a, Val b) {
    if (val_equal(&a, &b)) {
        return a;
    }
    if (a.kind == VAL_CLOB) {
        return a;
    }
    if (b.kind == VAL_CLOB) {
        return b;
    }
    return unknown_val();
}

/* ------------------------------------------------------------------ states */

static RegState *copy_state(Arena *arena, const RegState *state) {
    RegState *copy = arena_alloc(arena, sizeof(RegState));
    *copy = *state;
    copy->slots = arena_alloc(arena, (state->slot_count + 1) * sizeof(Slot));
    memcpy(copy->slots, state->slots, state->slot_count * sizeof(Slot));
    return copy;
}

static bool state_equal(const RegState *a, const RegState *b) {
    for (int r = 0; r < REG_FAMILY_COUNT; r++) {
        if (!val_equal(&a->regs[r], &b->regs[r])
            || a->defs[r].is_present != b->defs[r].is_present
            || !same_site(a->defs[r].site, b->defs[r].site)
            || a->first[r].is_present != b->first[r].is_present
            || !same_site(a->first[r].site, b->first[r].site)) {
            return false;
        }
    }
    if (a->slot_count != b->slot_count || a->depth.is_known != b->depth.is_known
        || a->depth.bytes != b->depth.bytes || a->frame_depth.is_known != b->frame_depth.is_known
        || a->frame_depth.bytes != b->frame_depth.bytes) {
        return false;
    }
    for (size_t i = 0; i < a->slot_count; i++) {
        if (a->slots[i].depth != b->slots[i].depth
            || !val_equal(&a->slots[i].value, &b->slots[i].value)) {
            return false;
        }
    }
    return true;
}

static bool depth_equal(Depth a, Depth b) {
    return a.is_known == b.is_known && (!a.is_known || a.bytes == b.bytes);
}

static RegState *join_states(Arena *arena, const RegState *a, const RegState *b) {
    RegState *joined = copy_state(arena, a);
    for (int r = 0; r < REG_FAMILY_COUNT; r++) {
        if (a->regs[r].kind != VAL_ABSENT || b->regs[r].kind != VAL_ABSENT) {
            joined->regs[r] = join_val(reg_value(a, r), reg_value(b, r));
        }
        if (a->defs[r].is_present || b->defs[r].is_present) {
            /* A missing entry reads as None, as dict.get gives it. */
            Site site_a = a->defs[r].is_present ? a->defs[r].site : NO_SITE;
            Site site_b = b->defs[r].is_present ? b->defs[r].site : NO_SITE;
            joined->defs[r] = (SiteEntry){ true, same_site(site_a, site_b) ? site_a : NO_SITE };
        }
        if (b->first[r].is_present
            && (!a->first[r].is_present
                || compare_site(b->first[r].site, a->first[r].site) < 0)) {
            joined->first[r] = b->first[r];
        }
    }
    /* Slots: only those both sides have. */
    joined->slot_count = 0;
    for (size_t i = 0; i < a->slot_count; i++) {
        for (size_t j = 0; j < b->slot_count; j++) {
            if (a->slots[i].depth == b->slots[j].depth) {
                joined->slots[joined->slot_count++] = (Slot){
                    a->slots[i].depth, join_val(a->slots[i].value, b->slots[j].value),
                };
            }
        }
    }
    if (!depth_equal(a->depth, b->depth)) {
        joined->depth = (Depth){ 0 };
    }
    if (!depth_equal(a->frame_depth, b->frame_depth)) {
        joined->frame_depth = (Depth){ 0 };
    }
    return joined;
}

/* Removes and returns the slot at `depth`, or unknown. */
static Val pop_slot(RegState *state, int64_t depth) {
    for (size_t i = 0; i < state->slot_count; i++) {
        if (state->slots[i].depth == depth) {
            Val value = state->slots[i].value;
            memmove(&state->slots[i], &state->slots[i + 1],
                    (state->slot_count - i - 1) * sizeof(Slot));
            state->slot_count -= 1;
            return value;
        }
    }
    return unknown_val();
}

static Val slot_value(const RegState *state, int64_t depth) {
    for (size_t i = 0; i < state->slot_count; i++) {
        if (state->slots[i].depth == depth) {
            return state->slots[i].value;
        }
    }
    return unknown_val();
}

/* Sets a slot; the array has room for one more (copy_state leaves it). */
static void set_slot(RegState *state, int64_t depth, Val value) {
    size_t i = 0;
    while (i < state->slot_count && state->slots[i].depth < depth) {
        i += 1;
    }
    if (i < state->slot_count && state->slots[i].depth == depth) {
        state->slots[i].value = value;
        return;
    }
    memmove(&state->slots[i + 1], &state->slots[i], (state->slot_count - i) * sizeof(Slot));
    state->slots[i] = (Slot){ depth, value };
    state->slot_count += 1;
}

/* Bytes a saved value takes on the stack: 16 for an xmm register, else 8. */
static int64_t slot_width(const Val *value) {
    return value->kind == VAL_ENTRY && value->family >= REG_XMM0 ? 16 : 8;
}

static RegState *entry_state(Arena *arena) {
    RegState *state = arena_alloc(arena, sizeof(RegState));
    state->slots = arena_alloc(arena, sizeof(Slot));
    for (int r = 0; r < REG_FAMILY_COUNT; r++) {
        bool is_tracked = (r < REG_XMM0 && r != REG_RSP) || (r >= REG_XMM0 && r < REG_XMM0 + 16);
        state->regs[r] = is_tracked ? entry_val(r) : (Val){ .kind = VAL_ABSENT };
        state->defs[r] = (SiteEntry){ is_tracked, NO_SITE };
        state->first[r] = (SiteEntry){ false, NO_SITE };
    }
    state->depth = (Depth){ true, 0 };
    return state;
}

/* ------------------------------------------------------------------ symbols and types */

static Str symbol_key(Arena *arena, size_t unit, Str name) {
    if (unit == PROGRAM_NONE) {
        return str_format(arena, "-:%.*s", STR_PRINT(name));
    }
    return str_format(arena, "%zu:%.*s", unit, STR_PRINT(name));
}

static const CType *content_of(const Values *values, size_t unit, Str name) {
    return map_get(&values->content, symbol_key(values->arena, unit, name));
}

static void set_content(Values *values, size_t unit, Str name, CType type) {
    CType *stored = arena_alloc(values->arena, sizeof(CType));
    *stored = type;
    map_put(&values->content, symbol_key(values->arena, unit, name), stored);
}

/* [symbol]: a memory operand that is just a symbol. */
static bool memory_symbol(const NasmOperand *operand, Str *name) {
    if (operand == nullptr || operand->kind != NASM_OPERAND_MEMORY) {
        return false;
    }
    const NasmMemory *memory = &operand->memory;
    if (memory->base != nullptr || memory->index != nullptr || memory->displacement == nullptr
        || memory->displacement->root == nullptr
        || memory->displacement->root->kind != NASM_NODE_SYMBOL) {
        return false;
    }
    *name = memory->displacement->root->text;
    return true;
}

static bool is_float_symbol(const Values *values, size_t unit, Str name) {
    if (unit == PROGRAM_NONE) {
        return false;
    }
    const CType *type = content_of(values, unit, name);
    if (type != nullptr && type->kind == CTYPE_FLOAT) {
        return true;
    }
    const NasmSymbolTable *table = program_unit(values->program, unit)->table;
    const NasmSymbol *symbol = map_get(&table->symbols, name);
    if (symbol == nullptr || symbol->kind != NASM_SYMBOL_LABEL) {
        return false;
    }
    const NasmOperation *op = &((NasmStatement *)vec_at(&table->statements,
                                                        symbol->statement))->op;
    if (op->kind != NASM_OP_DATA) {
        size_t next = symbol->statement + 1;
        if (next >= table->statements.count) {
            return false;
        }
        op = &((NasmStatement *)vec_at(&table->statements, next))->op;
    }
    if (op->kind != NASM_OP_DATA) {
        return false;
    }
    for (size_t k = 0; k < op->item_count; k++) {
        if (op->items[k].kind == NASM_ITEM_FLOAT) {
            return true;
        }
    }
    return false;
}

typedef enum : uint8_t {
    CLASS_INT,
    CLASS_FLOAT,
    CLASS_PTR,
    CLASS_CLOB,
    CLASS_UNKNOWN,
} ValueClass;

static ValueClass class_of_type(const CType *type) {
    switch (type->kind) {
    case CTYPE_POINTER:
        return CLASS_PTR;
    case CTYPE_INT:
    case CTYPE_BOOL:
        return CLASS_INT;
    case CTYPE_FLOAT:
        return CLASS_FLOAT;
    default:
        return CLASS_UNKNOWN;
    }
}

/* The class of a value and, when known, its C type. */
static ValueClass value_type(const Values *values, const Val *val, bool *has_type,
                             CType *type) {
    *has_type = false;
    switch (val->kind) {
    case VAL_IMM:
        return CLASS_INT;
    case VAL_CLOB:
        return CLASS_CLOB;
    case VAL_ADDR: {
        const CType *content = content_of(values, val->symbol_unit, val->name);
        if (content != nullptr) {
            *has_type = true;
            *type = ctype_address(*content);
        }
        return CLASS_PTR;
    }
    case VAL_LOAD: {
        if (is_float_symbol(values, val->symbol_unit, val->name)) {
            return CLASS_FLOAT;
        }
        const CType *content = content_of(values, val->symbol_unit, val->name);
        if (content == nullptr) {
            return CLASS_UNKNOWN;
        }
        *has_type = true;
        *type = *content;
        return class_of_type(content);
    }
    case VAL_RET: {
        const CFunction *function = val->name.length > 0
                                        ? prototypes_function(values->prototypes, val->name)
                                        : nullptr;
        if (function == nullptr || program_is_internal(values->program, val->name)) {
            return CLASS_UNKNOWN;
        }
        *has_type = true;
        *type = function->result;
        return class_of_type(&function->result);
    }
    default:
        return CLASS_UNKNOWN;
    }
}

/* What a pointer of type `type` points to. */
static CType dereference(const Values *values, CType type) {
    if (type.level > 1) {
        type.level -= 1;
        return type;
    }
    return prototypes_type(values->prototypes, type.base);
}

/* ------------------------------------------------------------------ callees */

typedef struct {
    Target target;
    bool is_internal;
} Callee;

static Callee callee_of(const Values *values, size_t unit, const NasmOperation *instruction) {
    Target target = program_target(values->program, unit, instruction);
    return (Callee){ target, target.kind == TARGET_FUNCTION || target.kind == TARGET_LABEL };
}

static const CFunction *prototype_of(const Values *values, const Callee *callee) {
    if (callee->target.name.length == 0 || callee->is_internal) {
        return nullptr;
    }
    return prototypes_function(values->prototypes, callee->target.name);
}

static CalleeEffect effect_of(const Values *values, const Callee *callee) {
    if (callee->is_internal && callee->target.function != nullptr) {
        size_t f = callee->target.function->index;
        /* Not known yet in the first round: optimistic. */
        return values->has_effect[f] ? values->effects[f] : (CalleeEffect){ 0, 0 };
    }
    const Abi *abi = project_abi_of(values->program->project, callee->target.name, false);
    return (CalleeEffect){ abi->caller_saved & ~abi_return_registers(), 0 };
}

static const Abi *function_abi(const Values *values, const Function *function) {
    return project_abi_of(values->program->project, function->name, true);
}

/* ------------------------------------------------------------------ transfer */

typedef struct {
    Values *values;
    Arena *arena;
    RegState *state;
    Site site;
} Step;

static void set_register(Step *step, int family, Val value) {
    RegState *state = step->state;
    state->regs[family] = value;
    state->defs[family] = (SiteEntry){ true, step->site };
    if (regset_has(step->values->abi->callee_saved, family) && !state->first[family].is_present
        && !is_entry_of(&value, family)) {
        state->first[family] = (SiteEntry){ true, step->site };
    }
}

static int operand_family(const NasmOperand *operand) {
    return operand != nullptr ? effects_operand_family(operand) : REG_NONE;
}

static bool is_register_family(const NasmOperand *operand, int family) {
    return operand != nullptr && operand->kind == NASM_OPERAND_REGISTER
           && regset_family(&operand->reg) == family;
}

/* The slot of [rsp + k] or [rbp + k], on the scale of push depths; false when unknown. */
static bool stack_slot(const Values *values, size_t unit, const RegState *state,
                       const NasmOperand *operand, int64_t *slot) {
    const NasmMemory *memory = &operand->memory;
    if (memory->index != nullptr || memory->base == nullptr) {
        return false;
    }
    int base = regset_family(memory->base);
    if (base != REG_RSP && base != REG_RBP) {
        return false;
    }
    int64_t k = 0;
    if (memory->displacement != nullptr
        && !program_constant(values->program, unit, memory->displacement, &k)) {
        return false;
    }
    Depth depth = base == REG_RSP ? state->depth : state->frame_depth;
    if (!depth.is_known) {
        return false;
    }
    *slot = depth.bytes - k;
    return true;
}

/* A move of a whole 64-bit register, or a whole xmm register, to or from memory. */
static bool is_full_move(Str m, const NasmOperand *operand) {
    static const char *const XMM_MOVES[] = {
        "movdqu", "movdqa", "movups", "movaps", "movupd", "movapd", "vmovdqu", "vmovdqa",
        "vmovups", "vmovaps", "vmovupd", "vmovapd", nullptr,
    };
    if (operand->kind != NASM_OPERAND_REGISTER) {
        return false;
    }
    if (operand->reg.bank == NASM_BANK_GPR) {
        return str_equal(m, STR_LIT("mov")) && operand->reg.width == 64;
    }
    if (operand->reg.bank == NASM_BANK_XMM) {
        return mnemonic_in(m, XMM_MOVES);
    }
    return false;
}

static void transfer_call(Step *step, size_t unit, const NasmOperation *instruction) {
    Values *values = step->values;
    RegState *state = step->state;
    Callee callee = callee_of(values, unit, instruction);
    Str name = callee.target.name;
    CalleeEffect effect = effect_of(values, &callee);
    Val clobbered = make_val(VAL_CLOB, step->site);
    clobbered.name = name;
    for (int r = 0; r < REG_FAMILY_COUNT; r++) {
        if (!regset_has(effect.destroyed, r) || state->regs[r].kind == VAL_ABSENT) {
            continue;
        }
        state->regs[r] = clobbered;
        state->defs[r] = (SiteEntry){ true, step->site };
        /* A callee of another convention may destroy a register this function must keep
           (main in Win64 calling System V code, which destroys rsi, rdi, xmm6-15). */
        if (regset_has(values->abi->callee_saved, r) && !state->first[r].is_present) {
            state->first[r] = (SiteEntry){ true, step->site };
        }
    }
    for (int r = 0; r < REG_FAMILY_COUNT; r++) {
        if (regset_has(effect.outputs, r)) {
            Val output = make_val(VAL_OUT, step->site);
            output.name = name;
            output.family = (int8_t)r;
            state->regs[r] = output;
            state->defs[r] = (SiteEntry){ true, step->site };
        }
    }
    const CFunction *prototype = prototype_of(values, &callee);
    Val result = make_val(VAL_RET, step->site);
    result.name = name;
    if (prototype != nullptr && prototype->result.kind == CTYPE_VOID) {
        result = clobbered;     /* a void function: rax holds garbage */
    }
    state->regs[REG_RAX] = result;
    state->regs[REG_XMM0] = result;
    state->defs[REG_RAX] = (SiteEntry){ true, step->site };
    state->defs[REG_XMM0] = (SiteEntry){ true, step->site };
}

/* push, pop, leave and writes to rsp: the depth and the slots. Returns false when the
   instruction is none of those. */
static bool transfer_stack(Step *step, size_t unit, const NasmOperation *instruction) {
    Values *values = step->values;
    RegState *state = step->state;
    Str m = instruction->word;
    const NasmOperand *destination = instruction->operand_count > 0 ? &instruction->operands[0]
                                                                    : nullptr;
    if (str_equal(m, STR_LIT("push"))) {
        Val value = reg_value(state, operand_family(destination));
        if (state->depth.is_known) {
            state->depth.bytes += 8;
            set_slot(state, state->depth.bytes, value);
        }
        return true;
    }
    if (str_equal(m, STR_LIT("pop"))) {
        Val value = unknown_val();
        if (state->depth.is_known) {
            value = pop_slot(state, state->depth.bytes);
            state->depth.bytes -= 8;
        }
        int r = operand_family(destination);
        if (r != REG_NONE && r != REG_RSP) {
            state->regs[r] = value;
            state->defs[r] = (SiteEntry){ true, step->site };
            if (regset_has(values->abi->callee_saved, r) && !is_entry_of(&value, r)
                && !state->first[r].is_present) {
                state->first[r] = (SiteEntry){ true, step->site };
            }
        }
        return true;
    }
    if (str_equal(m, STR_LIT("leave"))) {
        state->depth = state->frame_depth;
        Val value = unknown_val();
        if (state->depth.is_known) {
            value = pop_slot(state, state->depth.bytes);
            state->depth.bytes -= 8;
        }
        state->regs[REG_RBP] = value;
        return true;
    }
    if (!is_register_family(destination, REG_RSP)) {
        return false;
    }
    const NasmOperand *source = instruction->operand_count > 1 ? &instruction->operands[1]
                                                               : nullptr;
    int64_t n;
    bool is_constant = source != nullptr && source->kind == NASM_OPERAND_IMMEDIATE
                       && program_constant(values->program, unit, &source->expr, &n);
    bool is_sub = str_equal(m, STR_LIT("sub"));
    if ((is_sub || str_equal(m, STR_LIT("add"))) && is_constant && state->depth.is_known) {
        state->depth.bytes += is_sub ? n : -n;
        size_t kept = 0;
        for (size_t i = 0; i < state->slot_count; i++) {
            if (state->slots[i].depth <= state->depth.bytes) {
                state->slots[kept++] = state->slots[i];
            }
        }
        state->slot_count = kept;
    } else if (str_equal(m, STR_LIT("mov")) && is_register_family(source, REG_RBP)) {
        state->depth = state->frame_depth;
    } else if (!str_equal(m, STR_LIT("cmp")) && !str_equal(m, STR_LIT("test"))) {
        state->depth = (Depth){ 0 };
    }
    return true;
}

static void transfer(Step *step, size_t unit, const NasmOperation *instruction) {
    Values *values = step->values;
    RegState *state = step->state;
    Str m = instruction->word;
    size_t count = instruction->operand_count;
    const NasmOperand *destination = count > 0 ? &instruction->operands[0] : nullptr;
    const NasmOperand *source = count > 1 ? &instruction->operands[1] : nullptr;

    if (str_equal(m, STR_LIT("call"))) {
        transfer_call(step, unit, instruction);
        return;
    }
    if (transfer_stack(step, unit, instruction)) {
        return;
    }
    if (str_equal(m, STR_LIT("mov")) && is_register_family(destination, REG_RBP)
        && is_register_family(source, REG_RSP)) {
        state->frame_depth = state->depth;
        set_register(step, REG_RBP, unknown_val());
        return;
    }
    int64_t slot;
    if (destination != nullptr && destination->kind == NASM_OPERAND_MEMORY
        && stack_slot(values, unit, state, destination, &slot)) {
        int width = access_width(instruction, destination);
        if (width == 0) {
            width = 16;
        }
        /* A write over [entry - slot, + width) drops the slots it overlaps. */
        size_t kept = 0;
        for (size_t i = 0; i < state->slot_count; i++) {
            int64_t k = state->slots[i].depth;
            bool overlaps = -k < -slot + width
                            && -slot < -k + slot_width(&state->slots[i].value);
            if (!overlaps) {
                state->slots[kept++] = state->slots[i];
            }
        }
        state->slot_count = kept;
        if (count == 2 && source->kind == NASM_OPERAND_REGISTER && is_full_move(m, source)) {
            set_slot(state, slot, reg_value(state, operand_family(source)));   /* a save */
            return;
        }
    }
    int r = operand_family(destination);
    if (destination != nullptr && destination->kind == NASM_OPERAND_REGISTER
        && source != nullptr && source->kind == NASM_OPERAND_MEMORY
        && is_full_move(m, destination) && stack_slot(values, unit, state, source, &slot)
        && r != REG_NONE) {
        set_register(step, r, slot_value(state, slot));     /* a restore */
        return;
    }
    Effects effects = effects_of(instruction);
    static const char *const MOVES[] = {
        "mov", "movss", "movsd", "movd", "movq", "movaps", "movups", "lea", nullptr,
    };
    if (r != REG_NONE && mnemonic_in(m, MOVES) && count == 2) {
        int source_family = operand_family(source);
        if (source->kind == NASM_OPERAND_REGISTER && source_family != REG_NONE) {
            Val value = reg_value(state, source_family);
            if (value.kind == VAL_RET && destination->reg.bank == NASM_BANK_GPR
                && destination->reg.width < value.bits) {
                value.bits = (uint8_t)destination->reg.width;
            }
            set_register(step, r, value);
            return;
        }
        int64_t constant;
        if (source->kind == NASM_OPERAND_IMMEDIATE && str_equal(m, STR_LIT("mov"))) {
            Val value = unknown_val();
            if (program_constant(values->program, unit, &source->expr, &constant)) {
                value = make_val(VAL_IMM, step->site);
                value.number = constant;
            }
            set_register(step, r, value);
            return;
        }
        Str symbol;
        if (memory_symbol(source, &symbol)) {
            Val value = make_val(str_equal(m, STR_LIT("lea")) ? VAL_ADDR : VAL_LOAD, step->site);
            value.symbol_unit = program_defined_in(values->program, unit, symbol);
            value.name = symbol;
            set_register(step, r, value);
            return;
        }
    }
    static const char *const ZEROING[] = { "xor", "sub", "pxor", "xorps", "xorpd", nullptr };
    if (effects.write_count > 0 && mnemonic_in(m, ZEROING)
        && (effects.reads & ~regset_of(REG_RSP)) == 0 && r != REG_NONE) {
        Val zero = make_val(VAL_IMM, step->site);
        set_register(step, r, zero);
        return;
    }
    for (int w = 0; w < effects.write_count; w++) {
        if (effects.writes[w] != REG_RSP) {
            set_register(step, effects.writes[w], make_val(VAL_UNK, step->site));
        }
    }
}

/* ------------------------------------------------------------------ one function */

typedef struct {
    size_t statement;
    const RegState *state;
} WorkItem;

static void analyze(Values *values, const Function *function, FunctionResult *result) {
    const Program *program = values->program;
    if (result->is_analyzed) {
        arena_free(&result->arena);
    }
    *result = (FunctionResult){ .is_analyzed = true, .converged = true };
    arena_init(&result->arena, RESULT_ARENA_BLOCK);
    Arena *arena = &result->arena;
    size_t unit = function->unit;
    size_t count = program_unit(program, unit)->table->statements.count;
    result->states = arena_alloc(arena, count * sizeof(RegState *) + 1);
    vec_init(&result->order, arena, sizeof(size_t));
    vec_init(&result->returns, arena, sizeof(StateAt));
    if (function->entry == PROGRAM_NONE) {
        return;
    }
    values->abi = function_abi(values, function);
    int *visits = arena_alloc(arena, count * sizeof(int) + 1);

    Vec work;                   /* WorkItem, taken from the end (last in, first out) */
    vec_init(&work, arena, sizeof(WorkItem));
    *(WorkItem *)vec_push(&work) = (WorkItem){ function->entry, entry_state(arena) };
    while (work.count > 0) {
        WorkItem item = *(WorkItem *)vec_at(&work, work.count - 1);
        work.count -= 1;
        size_t i = item.statement;
        const RegState *state = item.state;
        const RegState *old = result->states[i];
        if (old != nullptr) {
            RegState *joined = join_states(arena, old, state);
            if (state_equal(joined, old)) {
                continue;
            }
            visits[i] += 1;
            if (visits[i] > MAX_REVISITS) {
                result->converged = false;
                continue;
            }
            state = joined;
        } else {
            *(size_t *)vec_push(&result->order) = i;
        }
        result->states[i] = state;

        const NasmOperation *instruction = program_instruction(program, unit, i);
        Str m = instruction->word;
        if (mnemonic_is_return(m)) {
            *(StateAt *)vec_push(&result->returns) = (StateAt){ i, state };
            continue;
        }
        if (mnemonic_is_stop(m)) {
            continue;
        }
        size_t next = program_next_instruction(program, unit, i);
        if (str_equal(m, STR_LIT("jmp")) || mnemonic_is_conditional_jump(m)) {
            Target target = program_target(program, unit, instruction);
            if (!str_equal(m, STR_LIT("jmp")) && next != PROGRAM_NONE) {
                *(WorkItem *)vec_push(&work) = (WorkItem){ next, state };
            }
            bool is_inside = target.kind == TARGET_LABEL
                             || (target.kind == TARGET_FUNCTION && target.function == function);
            if (is_inside && target.statement != PROGRAM_NONE && target.unit == unit) {
                *(WorkItem *)vec_push(&work) = (WorkItem){ target.statement, state };
            }
            continue;
        }
        Step step = { values, arena, copy_state(arena, state), { unit, i } };
        transfer(&step, unit, instruction);
        if (next != PROGRAM_NONE) {
            *(WorkItem *)vec_push(&work) = (WorkItem){ next, step.state };
        }
    }
}

/* What the function does to its callers' registers: the caller-saved ones it destroys and
   those it leaves set on purpose. */
static CalleeEffect summarize(const Values *values, const Function *function,
                              const FunctionResult *result) {
    RegSet destroyed = 0;
    RegSet defined = 0;
    const Abi *abi = function_abi(values, function);
    RegSet watched = abi->caller_saved | abi_return_registers();
    for (size_t k = 0; k < result->returns.count; k++) {
        const RegState *state = ((StateAt *)vec_at(&result->returns, k))->state;
        for (int r = 0; r < REG_FAMILY_COUNT; r++) {
            if (!regset_has(watched, r)) {
                continue;
            }
            Val value = reg_value(state, r);
            if (is_entry_of(&value, r)) {
                continue;
            }
            if (value.kind == VAL_CLOB) {
                destroyed |= regset_of(r);
            } else {
                defined |= regset_of(r);
            }
        }
    }
    RegSet returns = abi_return_registers();
    return (CalleeEffect){ destroyed & ~returns, defined & ~destroyed & ~returns };
}

/* ------------------------------------------------------------------ signatures */

typedef struct {
    int family;
    CType type;
} Parameter;

typedef struct {
    Parameter items[16];
    int count;
    const Abi *abi;
    const CFunction *prototype;
} Signature;

/* The parameters of the callee known to be in registers, in order. */
static Signature signature_of(const Values *values, const Callee *callee) {
    Signature signature = { 0 };
    signature.abi = project_abi_of(values->program->project, callee->target.name,
                                   callee->is_internal);
    if (callee->is_internal) {
        if (callee->target.function == nullptr) {
            return signature;
        }
        const CType *const *inherited = values->inherited[callee->target.function->index];
        for (int position = 0; position < REG_FAMILY_COUNT; position++) {
            int r = regset_by_name(position);
            if (inherited[r] != nullptr) {
                signature.items[signature.count++] = (Parameter){ r, *inherited[r] };
            }
        }
        return signature;
    }
    signature.prototype = prototype_of(values, callee);
    if (signature.prototype == nullptr) {
        return signature;
    }
    const Vec *parameters = &signature.prototype->parameters;
    size_t count = parameters->count;
    bool *is_float = arena_alloc(values->arena, count + 1);
    int *registers = arena_alloc(values->arena, (count + 1) * sizeof(int));
    for (size_t p = 0; p < count; p++) {
        is_float[p] = ((CParameter *)vec_at(parameters, p))->type.kind == CTYPE_FLOAT;
    }
    abi_argument_registers(signature.abi, is_float, count, registers);
    for (size_t p = 0; p < count && signature.count < 16; p++) {
        if (registers[p] != REG_NONE) {
            CType type = ((CParameter *)vec_at(parameters, p))->type;
            signature.items[signature.count++] = (Parameter){ registers[p], type };
        }
    }
    return signature;
}

static bool is_argument_register(const Abi *abi, int family) {
    return regset_has(abi_argument_set(abi), family);
}

/* What the calls tell about symbols and parameters: a symbol whose address goes to a T**
   holds a T*, a symbol that gets a call's T* result holds a T*, a parameter passed on
   unchanged to a typed call has that type. Returns whether anything new was learned. */
static bool collect_evidence(Values *values) {
    const Program *program = values->program;
    bool changed = false;
    for (size_t f = 0; f < values->function_count; f++) {
        const Function *function = values->functions[f];
        const FunctionResult *result = &values->results[function->index];
        size_t unit = function->unit;
        for (size_t k = 0; k < result->order.count; k++) {
            size_t i = *(size_t *)vec_at(&result->order, k);
            const RegState *state = result->states[i];
            const NasmOperation *instruction = program_instruction(program, unit, i);
            if (str_equal(instruction->word, STR_LIT("call"))) {
                Callee callee = callee_of(values, unit, instruction);
                Signature signature = signature_of(values, &callee);
                const Abi *abi = function_abi(values, function);
                for (int p = 0; p < signature.count; p++) {
                    const Parameter *parameter = &signature.items[p];
                    Val value = reg_value(state, parameter->family);
                    if (value.kind == VAL_ADDR && parameter->type.kind == CTYPE_POINTER
                        && content_of(values, value.symbol_unit, value.name) == nullptr) {
                        set_content(values, value.symbol_unit, value.name,
                                    dereference(values, parameter->type));
                        changed = true;
                    }
                    const CType **inherited = values->inherited[function->index];
                    if (value.kind == VAL_ENTRY && is_argument_register(abi, value.family)
                        && inherited[value.family] == nullptr) {
                        CType *stored = arena_alloc(values->arena, sizeof(CType));
                        *stored = parameter->type;
                        inherited[value.family] = stored;
                        changed = true;
                    }
                }
                continue;
            }
            if (!str_equal(instruction->word, STR_LIT("mov")) || instruction->operand_count != 2
                || instruction->operands[1].kind != NASM_OPERAND_REGISTER) {
                continue;
            }
            Str symbol;
            if (!memory_symbol(&instruction->operands[0], &symbol)) {
                continue;
            }
            size_t symbol_unit = program_defined_in(program, unit, symbol);
            Val value = reg_value(state, operand_family(&instruction->operands[1]));
            if (content_of(values, symbol_unit, symbol) != nullptr || value.kind != VAL_RET) {
                continue;
            }
            bool has_type;
            CType type;
            if (value_type(values, &value, &has_type, &type) == CLASS_PTR && has_type) {
                set_content(values, symbol_unit, symbol, type);
                changed = true;
            }
        }
    }
    return changed;
}

/* ------------------------------------------------------------------ rules */

typedef struct {
    Values *values;
    const Function *function;
    size_t unit;
    FindingList *findings;
} Checker;

static void add(Checker *checker, const char *rule, size_t i, Str message, Site related,
                Str subject) {
    const Program *program = checker->values->program;
    Finding *finding = program_finding(program, rule, checker->unit, i, message,
                                       checker->function);
    if (has_site(related)) {
        *(FindingLocation *)vec_push(&finding->related) = program_location(
            program, program_site(program, related.unit, related.statement));
    }
    finding->subject = subject;
    finding_list_add(checker->findings, finding);
}

static Str callee_label(Str name) {
    return name.length > 0 ? name : STR_LIT("(indireto)");
}

/* PRT004: a result (in rax or copied to another register) tested with the wrong width. */
static void check_result_width(Checker *checker, size_t i, const NasmOperation *instruction,
                               const RegState *state) {
    Arena *arena = checker->values->arena;
    for (size_t k = 0; k < instruction->operand_count; k++) {
        const NasmOperand *operand = &instruction->operands[k];
        if (operand->kind != NASM_OPERAND_REGISTER || operand->reg.bank != NASM_BANK_GPR) {
            continue;
        }
        int r = regset_family(&operand->reg);
        Val value = reg_value(state, r);
        if (value.kind != VAL_RET) {
            continue;
        }
        bool has_type;
        CType type;
        value_type(checker->values, &value, &has_type, &type);
        if (!has_type) {
            continue;
        }
        int width = operand->reg.width;
        int tested = width < value.bits ? width : value.bits;
        Str name = nasm_register_name(&operand->reg);
        Str via = value.bits >= width
                      ? name
                      : str_format(arena, "%.*s (copia de %d bits)", STR_PRINT(name), value.bits);
        Str type_text = ctype_text(arena, type);
        Str subject = regset_name(r);
        if (type.kind == CTYPE_BOOL && width > 8) {
            add(checker, "PRT004", i,
                str_format(arena, "retorno bool de %.*s testado em %.*s (so AL e definido)",
                           STR_PRINT(value.name), STR_PRINT(name)),
                NO_SITE, subject);
        } else if ((type.kind == CTYPE_POINTER || (type.kind == CTYPE_INT && type.bits == 64))
                   && tested < 64) {
            add(checker, "PRT004", i,
                str_format(arena, "retorno de 64 bits (%.*s) de %.*s testado so em %.*s",
                           STR_PRINT(type_text), STR_PRINT(value.name), STR_PRINT(via)),
                NO_SITE, subject);
        } else if (type.kind == CTYPE_INT && type.bits == 32 && width == 64 && value.bits == 64) {
            add(checker, "PRT004", i,
                str_format(arena, "retorno de 32 bits (%.*s) de %.*s testado em %.*s: os bits "
                                  "32-63 nao sao definidos pela ABI",
                           STR_PRINT(type_text), STR_PRINT(value.name), STR_PRINT(name)),
                NO_SITE, subject);
        }
        return;
    }
}

static bool is_float_argument(const Abi *abi, int family) {
    for (int a = 0; a < abi->float_argument_count; a++) {
        if (abi->float_arguments[a] == family) {
            return true;
        }
    }
    return false;
}

/* ABI002 for arguments, PRT001-PRT003: the arguments of a call against the callee. */
static void check_call(Checker *checker, size_t i, const NasmOperation *instruction,
                       const RegState *state, const Abi *function_abi) {
    Values *values = checker->values;
    Arena *arena = values->arena;
    Callee callee = callee_of(values, checker->unit, instruction);
    Signature signature = signature_of(values, &callee);
    if (signature.count == 0 && signature.prototype == nullptr) {
        return;
    }
    Str label = callee_label(callee.target.name);
    for (int p = 0; p < signature.count; p++) {
        const Parameter *parameter = &signature.items[p];
        Val value = reg_value(state, parameter->family);
        if (value.kind == VAL_CLOB && parameter->type.kind != CTYPE_FLOAT && has_site(value.site)) {
            Str reg = regset_name(parameter->family);
            add(checker, "ABI002", i,
                str_format(arena, "%.*s (argumento %d de %.*s) foi destruido pelo call %.*s e nao "
                                  "foi recarregado antes deste call",
                           STR_PRINT(reg), p + 1, STR_PRINT(label),
                           STR_PRINT(callee_label(value.name))),
                value.site, reg);
        }
    }
    RegSet used = 0;
    for (int p = 0; p < signature.count; p++) {
        const Parameter *parameter = &signature.items[p];
        CType expected = parameter->type;
        Str reg = regset_name(parameter->family);
        used |= regset_of(parameter->family);
        Val value = reg_value(state, parameter->family);
        bool has_type;
        CType type;
        ValueClass class = value_type(values, &value, &has_type, &type);
        Str expected_text = ctype_text(arena, expected);
        if (expected.kind == CTYPE_FLOAT) {
            if (class == CLASS_CLOB) {
                add(checker, "PRT003", i,
                    str_format(arena, "parametro float de %.*s em %.*s, destruido por call "
                                      "anterior",
                               STR_PRINT(label), STR_PRINT(reg)),
                    value.site, reg);
            } else if (value.kind == VAL_ENTRY && !is_float_argument(function_abi, value.family)) {
                add(checker, "PRT003", i,
                    str_format(arena, "parametro float de %.*s em %.*s, que nao foi definido "
                                      "nesta funcao (nem e argumento dela)",
                               STR_PRINT(label), STR_PRINT(reg)),
                    NO_SITE, reg);
            }
            continue;
        }
        if (class == CLASS_FLOAT) {
            add(checker, "PRT003", i,
                str_format(arena, "valor float em %.*s, parametro inteiro/ponteiro (%.*s) de %.*s",
                           STR_PRINT(reg), STR_PRINT(expected_text), STR_PRINT(label)),
                value.site, (Str){ 0 });
            continue;
        }
        if (expected.kind == CTYPE_POINTER) {
            if (class == CLASS_INT && value.kind == VAL_IMM && value.number != 0) {
                add(checker, "PRT001", i,
                    str_format(arena, "inteiro %lld passado em %.*s para parametro ponteiro (%.*s) "
                                      "de %.*s",
                               (long long)value.number, STR_PRINT(reg), STR_PRINT(expected_text),
                               STR_PRINT(label)),
                    value.site, (Str){ 0 });
            } else if (class == CLASS_PTR && has_type && type.level != expected.level) {
                const char *how = type.level < expected.level ? "conteudo" : "endereco";
                add(checker, "PRT002", i,
                    str_format(arena, "%.*s recebe %.*s (%s do simbolo) mas %.*s espera %.*s",
                               STR_PRINT(reg), STR_PRINT(ctype_text(arena, type)), how,
                               STR_PRINT(label), STR_PRINT(expected_text)),
                    value.site, (Str){ 0 });
            }
        } else if ((expected.kind == CTYPE_INT || expected.kind == CTYPE_BOOL)
                   && class == CLASS_PTR
                   && (value.kind == VAL_ADDR || value.kind == VAL_RET)) {
            add(checker, "PRT001", i,
                str_format(arena, "ponteiro passado em %.*s para parametro inteiro (%.*s) de %.*s",
                           STR_PRINT(reg), STR_PRINT(expected_text), STR_PRINT(label)),
                value.site, (Str){ 0 });
        }
    }
    /* The same value in two parameters of incompatible types. */
    for (int a = 0; a < signature.count; a++) {
        for (int b = a + 1; b < signature.count; b++) {
            const Parameter *pa = &signature.items[a];
            const Parameter *pb = &signature.items[b];
            Val va = reg_value(state, pa->family);
            Val vb = reg_value(state, pb->family);
            if (!val_equal(&va, &vb) || va.kind == VAL_IMM || va.kind == VAL_UNK
                || va.kind == VAL_CLOB) {
                continue;
            }
            bool a_pointer = pa->type.kind == CTYPE_POINTER;
            bool b_pointer = pb->type.kind == CTYPE_POINTER;
            if (a_pointer == b_pointer || pa->type.kind == CTYPE_FLOAT
                || pb->type.kind == CTYPE_FLOAT) {
                continue;
            }
            SiteEntry definition = state->defs[pb->family];
            if (!definition.is_present || !has_site(definition.site)) {
                definition = state->defs[pa->family];
            }
            Site related = definition.is_present ? definition.site : NO_SITE;
            add(checker, "PRT001", i,
                str_format(arena, "o mesmo valor vai em %.*s (%.*s) e %.*s (%.*s) para %.*s",
                           STR_PRINT(regset_name(pa->family)),
                           STR_PRINT(ctype_text(arena, pa->type)),
                           STR_PRINT(regset_name(pb->family)),
                           STR_PRINT(ctype_text(arena, pb->type)), STR_PRINT(label)),
                related, (Str){ 0 });
        }
    }
    /* A float in an integer argument register the callee does not use. */
    const Abi *abi = signature.abi;
    for (int a = 0; a < abi->integer_argument_count; a++) {
        int reg = abi->integer_arguments[a];
        if (regset_has(used, reg)) {
            continue;
        }
        Val value = reg_value(state, reg);
        if (value.kind == VAL_LOAD && is_float_symbol(values, value.symbol_unit, value.name)
            && has_site(value.site)) {
            add(checker, "PRT003", i,
                str_format(arena, "valor float em %.*s (registrador inteiro) na chamada de %.*s",
                           STR_PRINT(regset_name(reg)), STR_PRINT(label)),
                value.site, (Str){ 0 });
        }
    }
}

typedef struct {
    const char *rule;
    Site first;
    RegSet registers;
    Vec returns;                /* Site */
} SavedGroup;

static int compare_groups(const void *a, const void *b) {
    const SavedGroup *x = a;
    const SavedGroup *y = b;
    int by_rule = strcmp(x->rule, y->rule);
    return by_rule != 0 ? by_rule : compare_site(x->first, y->first);
}

static int compare_sites(const void *a, const void *b) {
    return compare_site(*(const Site *)a, *(const Site *)b);
}

static int compare_names(const void *a, const void *b) {
    Str x = regset_name(*(const int *)a);
    Str y = regset_name(*(const int *)b);
    if (x.length != y.length) {
        return x.length < y.length ? -1 : 1;
    }
    return memcmp(x.data, y.data, x.length);
}

/* ABI001 and ABI004: one finding per (rule, first change), with all its registers and rets. */
static void check_saved_registers(Checker *checker, const FunctionResult *result,
                                  const Abi *abi) {
    Values *values = checker->values;
    const Program *program = values->program;
    Arena *arena = values->arena;
    Vec groups;
    vec_init(&groups, arena, sizeof(SavedGroup));
    for (size_t k = 0; k < result->returns.count; k++) {
        const StateAt *at = vec_at(&result->returns, k);
        for (int r = 0; r < REG_FAMILY_COUNT; r++) {
            Val value = reg_value(at->state, r);
            if (!regset_has(abi->callee_saved, r) || is_entry_of(&value, r)
                || !at->state->first[r].is_present) {
                continue;
            }
            const char *rule = abi == &ABI_WIN64 && r >= REG_XMM0 ? "ABI004" : "ABI001";
            Site first = at->state->first[r].site;
            SavedGroup *group = nullptr;
            for (size_t g = 0; g < groups.count && group == nullptr; g++) {
                SavedGroup *candidate = vec_at(&groups, g);
                if (strcmp(candidate->rule, rule) == 0 && same_site(candidate->first, first)) {
                    group = candidate;
                }
            }
            if (group == nullptr) {
                group = vec_push(&groups);
                *group = (SavedGroup){ .rule = rule, .first = first };
                vec_init(&group->returns, arena, sizeof(Site));
            }
            group->registers |= regset_of(r);
            Site ret = { checker->unit, at->statement };
            bool is_known = false;
            for (size_t s = 0; s < group->returns.count && !is_known; s++) {
                is_known = same_site(*(Site *)vec_at(&group->returns, s), ret);
            }
            if (!is_known) {
                *(Site *)vec_push(&group->returns) = ret;
            }
        }
    }
    qsort(groups.items, groups.count, sizeof(SavedGroup), compare_groups);
    for (size_t g = 0; g < groups.count; g++) {
        SavedGroup *group = vec_at(&groups, g);
        int names[REG_FAMILY_COUNT];
        int count = 0;
        for (int r = 0; r < REG_FAMILY_COUNT; r++) {
            if (regset_has(group->registers, r)) {
                names[count++] = r;
            }
        }
        qsort(names, (size_t)count, sizeof(int), compare_names);
        StrBuilder listed;
        StrBuilder subject;
        str_builder_init(&listed, arena);
        str_builder_init(&subject, arena);
        for (int n = 0; n < count; n++) {
            str_builder_append(&listed, n > 0 ? STR_LIT(", ") : STR_LIT(""));
            str_builder_append(&subject, n > 0 ? STR_LIT(",") : STR_LIT(""));
            str_builder_append(&listed, regset_name(names[n]));
            str_builder_append(&subject, regset_name(names[n]));
        }
        const NasmOperation *first = program_instruction(program, group->first.unit,
                                                         group->first.statement);
        Str how = (Str){ 0 };
        if (str_equal(first->word, STR_LIT("call"))) {
            Target target = program_target(program, group->first.unit, first);
            how = str_format(arena, " pelo call %.*s", STR_PRINT(callee_label(target.name)));
        }
        const char *kind = strcmp(group->rule, "ABI004") == 0 ? "callee-saved Win64"
                                                              : "callee-saved";
        Str message = str_format(arena, "%.*s (%s) alterado(s)%.*s e nao restaurado(s) antes do "
                                        "ret",
                                 STR_PRINT(str_builder_result(&listed)), kind, STR_PRINT(how));
        Finding *finding = program_finding(program, group->rule, group->first.unit,
                                           group->first.statement, message, checker->function);
        qsort(group->returns.items, group->returns.count, sizeof(Site), compare_sites);
        for (size_t s = 0; s < group->returns.count; s++) {
            const Site *ret = vec_at(&group->returns, s);
            *(FindingLocation *)vec_push(&finding->related) = program_location(
                program, program_site(program, ret->unit, ret->statement));
        }
        finding->subject = str_builder_result(&subject);
        finding_list_add(checker->findings, finding);
    }
}

static void check_function(Values *values, const Function *function, FindingList *findings) {
    const Program *program = values->program;
    Arena *arena = values->arena;
    const FunctionResult *result = &values->results[function->index];
    Checker checker = { values, function, function->unit, findings };
    size_t unit = function->unit;
    const Abi *abi = function_abi(values, function);
    size_t count = program_unit(program, unit)->table->statements.count;
    for (size_t i = 0; i < count; i++) {
        const RegState *state = result->states[i];
        if (state == nullptr) {
            continue;
        }
        const NasmOperation *instruction = program_instruction(program, unit, i);
        Str m = instruction->word;
        bool is_call = str_equal(m, STR_LIT("call"));
        Effects effects = effects_of(instruction);
        const Val *rax = &state->regs[REG_RAX];
        if (!is_call && regset_has(effects.reads, REG_RAX) && rax->kind == VAL_RET
            && has_site(rax->site)) {
            const NasmOperation *call = program_instruction(program, rax->site.unit,
                                                            rax->site.statement);
            Target target = program_target(program, rax->site.unit, call);
            size_t f = target.kind == TARGET_FUNCTION ? target.function->index : PROGRAM_NONE;
            if (f != PROGRAM_NONE && !values->has_result_use[f]) {
                values->has_result_use[f] = true;
                values->result_use[f] = (Site){ unit, i };
                *(const Function **)vec_push(&values->result_use_order) = target.function;
            }
        }
        if (!is_call) {
            /* ABI002: a register read after a call destroyed it. */
            for (int position = 0; position < REG_FAMILY_COUNT; position++) {
                int r = regset_by_name(position);
                const Val *value = &state->regs[r];
                if (!regset_has(effects.reads, r) || value->kind != VAL_CLOB
                    || !has_site(value->site)) {
                    continue;
                }
                Str reg = regset_name(r);
                add(&checker, "ABI002", i,
                    str_format(arena, "%.*s lido depois de call %.*s, que o destroi (em pelo "
                                      "menos um caminho)",
                               STR_PRINT(reg), STR_PRINT(callee_label(value->name))),
                    value->site, reg);
            }
        }
        if (str_equal(m, STR_LIT("test")) || str_equal(m, STR_LIT("cmp"))) {
            check_result_width(&checker, i, instruction, state);
        }
        if (is_call) {
            check_call(&checker, i, instruction, state, abi);
        }
    }
    check_saved_registers(&checker, result, abi);
}

/* RET001: a project function whose rax its callers use, with a path to ret that never sets
   rax. */
static void check_returns(Values *values, FindingList *findings) {
    const Program *program = values->program;
    Arena *arena = values->arena;
    for (size_t u = 0; u < values->result_use_order.count; u++) {
        const Function *function = *(const Function **)vec_at(&values->result_use_order, u);
        const FunctionResult *result = &values->results[function->index];
        if (!result->is_analyzed || values->is_unconverged[function->index]) {
            continue;
        }
        Site use = values->result_use[function->index];
        for (size_t k = 0; k < result->returns.count; k++) {
            const StateAt *at = vec_at(&result->returns, k);
            Val rax = reg_value(at->state, REG_RAX);
            Str why;
            if (rax.kind == VAL_ENTRY) {
                why = STR_LIT("rax nao e definido em nenhuma instrucao deste caminho");
            } else if (rax.kind == VAL_CLOB) {
                why = str_format(arena, "rax ficou com o lixo deixado por call %.*s (sem valor de "
                                        "retorno)",
                                 STR_PRINT(rax.name.length > 0 ? rax.name
                                                               : STR_LIT("(indireto)")));
            } else {
                continue;
            }
            Str message = str_format(arena, "%.*s devolve valor em rax (usado pelo chamador em "
                                            "'related'), mas neste caminho %.*s; defina rax antes "
                                            "do ret (ex.: xor eax, eax para falha)",
                                     STR_PRINT(function->name), STR_PRINT(why));
            Finding *finding = program_finding(program, "RET001", function->unit, at->statement,
                                               message, function);
            *(FindingLocation *)vec_push(&finding->related) = program_location(
                program, program_site(program, use.unit, use.statement));
            finding->subject = STR_LIT("rax");
            finding_list_add(findings, finding);
        }
    }
}

/* ------------------------------------------------------------------ the analysis */

static int compare_functions(const void *a, const void *b) {
    const Function *x = *(const Function *const *)a;
    const Function *y = *(const Function *const *)b;
    if (x->unit != y->unit) {
        return x->unit < y->unit ? -1 : 1;
    }
    return x->label < y->label ? -1 : x->label > y->label;
}

void values_load_prototypes(const Program *program, Prototypes *prototypes) {
    const Project *project = program->project;
    prototypes_init(prototypes, program->arena, project->default_abi == &ABI_WIN64);
    Vec wanted;
    vec_init(&wanted, program->arena, sizeof(Str));
    for (size_t u = 0; u < program->units.count; u++) {
        const Map *externs = &program_unit(program, u)->table->externs;
        for (size_t e = 0; e < externs->entries.count; e++) {
            *(Str *)vec_push(&wanted) = ((MapEntry *)vec_at(&externs->entries, e))->key;
        }
    }
    prototypes_load(prototypes, &project->c_sources, &project->c_include_dirs, &wanted);
}

/* Sets up the analysis and runs it to its fixed point: every function's states, the effects
   of project functions and the evidence of types. */
static void run_values(Values *values, const Program *program, const Prototypes *prototypes) {
    Arena *arena = program->arena;
    size_t count = program->functions.count;
    *values = (Values){ .program = program, .prototypes = prototypes, .arena = arena };
    values->function_count = count;
    values->functions = arena_alloc(arena, count * sizeof(Function *) + 1);
    for (size_t f = 0; f < count; f++) {
        values->functions[f] = *(Function **)vec_at(&program->functions, f);
    }
    qsort(values->functions, count, sizeof(Function *), compare_functions);
    values->results = arena_alloc(arena, count * sizeof(FunctionResult) + 1);
    values->has_effect = arena_alloc(arena, count + 1);
    values->effects = arena_alloc(arena, count * sizeof(CalleeEffect) + 1);
    values->is_unconverged = arena_alloc(arena, count + 1);
    values->inherited = arena_alloc(arena, count * sizeof(*values->inherited) + 1);
    values->has_result_use = arena_alloc(arena, count + 1);
    values->result_use = arena_alloc(arena, count * sizeof(Site) + 1);
    vec_init(&values->result_use_order, arena, sizeof(const Function *));
    map_init(&values->content, arena);
    const Project *project = program->project;
    for (size_t t = 0; t < project->types.count; t++) {
        const ProjectType *declared = vec_at(&project->types, t);
        CType type = prototypes_type(prototypes, declared->type);
        for (size_t u = 0; u < program->units.count; u++) {
            set_content(values, program_defined_in(program, u, declared->symbol),
                        declared->symbol, type);
        }
    }

    bool changed = true;
    for (int round = 0; round < MAX_ROUNDS && changed; round++) {
        changed = false;
        for (size_t f = 0; f < count; f++) {
            const Function *function = values->functions[f];
            FunctionResult *result = &values->results[function->index];
            analyze(values, function, result);
            CalleeEffect effect = summarize(values, function, result);
            CalleeEffect *known = &values->effects[function->index];
            if (!values->has_effect[function->index] || known->destroyed != effect.destroyed
                || known->outputs != effect.outputs) {
                values->has_effect[function->index] = true;
                *known = effect;
                changed = true;
            }
        }
    }
    if (changed) {
        /* The effects across functions did not settle: nothing can be trusted. */
        for (size_t f = 0; f < count; f++) {
            values->is_unconverged[f] = true;
        }
    }
    for (int round = 0; round < MAX_ROUNDS && collect_evidence(values); round++) {
    }
}

static void free_results(Values *values) {
    for (size_t f = 0; f < values->function_count; f++) {
        if (values->results[f].is_analyzed) {
            arena_free(&values->results[f].arena);
        }
    }
}

FindingList values_check(const Program *program, const Prototypes *prototypes) {
    Values values;
    run_values(&values, program, prototypes);
    FindingList findings;
    finding_list_init(&findings, program->arena);
    for (size_t f = 0; f < values.function_count; f++) {
        const Function *function = values.functions[f];
        if (!values.results[function->index].converged) {
            values.is_unconverged[function->index] = true;
        }
        if (!values.is_unconverged[function->index]) {
            check_function(&values, function, &findings);
        }
    }
    check_returns(&values, &findings);
    free_results(&values);
    return findings;
}

static Val unknown_absent(void) {
    return (Val){ .kind = VAL_ABSENT, .site = NO_SITE };
}

static Str kind_name(ValKind kind) {
    switch (kind) {
    case VAL_ABSENT: return STR_LIT("");
    case VAL_ENTRY: return STR_LIT("entry");
    case VAL_IMM: return STR_LIT("imm");
    case VAL_ADDR: return STR_LIT("addr");
    case VAL_LOAD: return STR_LIT("load");
    case VAL_RET: return STR_LIT("ret");
    case VAL_OUT: return STR_LIT("out");
    case VAL_CLOB: return STR_LIT("clob");
    case VAL_UNK: return STR_LIT("unk");
    }
    return STR_LIT("unk");
}

bool values_origin(const Program *program, const Prototypes *prototypes, size_t unit,
                   size_t statement, int family, ValueOrigin *origin) {
    Values values;
    run_values(&values, program, prototypes);
    bool found = false;
    for (size_t f = 0; f < values.function_count && !found; f++) {
        const Function *function = values.functions[f];
        const FunctionResult *result = &values.results[function->index];
        if (function->unit != unit || !result->is_analyzed || result->states[statement] == nullptr) {
            continue;
        }
        Val value = family >= 0 ? result->states[statement]->regs[family] : unknown_absent();
        *origin = (ValueOrigin){ .kind = kind_name(value.kind), .has_site = has_site(value.site),
                                 .site_unit = value.site.unit,
                                 .site_statement = value.site.statement };
        found = true;
    }
    free_results(&values);
    return found;
}
