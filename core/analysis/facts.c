/*
 * analysis/facts.c — the static facts of the TimeFlow file. See facts.h.
 *
 * Each function is walked in source order with, for each general purpose register, the set
 * of variables its value comes from. Variables are numbered per function (at most
 * TRACKED of them are followed at once; later ones still get their read and write facts).
 */
#include "analysis/facts.h"

#include <string.h>

#include "analysis/access.h"
#include "analysis/effects.h"
#include "analysis/mnemonics.h"
#include "analysis/regset.h"
#include "base/map.h"
#include "nasm/symbols.h"

constexpr int TRACKED = 64;
constexpr int GPR_COUNT = REG_XMM0;

typedef uint64_t SymbolSet;

/* Write their memory operand without reading it first. */
static const char *const PURE_WRITE[] = { "mov", "pop", "movd", "movq", "movss", "movsd",
                                          "movaps", "movups", "movdqa", "movdqu", nullptr };

/* Leave the flags as they were: a jump after them tests something older. */
static const char *const NO_FLAGS[] = {
    "mov", "movzx", "movsx", "lea", "push", "pop", "xchg", "not", "bswap", "cbw", "cwd",
    "cwde", "cdq", "cdqe", "cqo", "nop", "in", "out", "int", "call", "pusha", "popa",
    "pushf", "lodsb", "lodsw", "lodsd", "stosb", "stosw", "stosd", "movsb", "movsw", nullptr,
};

typedef struct {
    Arena *arena;
    const Program *program;
    Vec facts;                          /* StaticFact */
    Map index;                          /* "unit:statement:symbol" -> index + 1 */
    Str names[TRACKED];                 /* the variables of the current function */
    int name_count;
    SymbolSet carried[GPR_COUNT];       /* where each register's value comes from */
    RegSet tables;                      /* registers holding a variable's address (lea) */
    SymbolSet pointing[GPR_COUNT];      /* the variables whose address each register holds */
    /* A register loaded from one variable and only changed by itself since (x + 1): the
       statement of the load and the variable's bit, or -1. Storing it back to the same
       variable makes that load half of an update (x++ compiled as load, add, store). */
    size_t load_statement[GPR_COUNT];
    int load_bit[GPR_COUNT];
    const Function *owner;              /* the function being walked, or nullptr */
    Map slots;                          /* "[rbp-8]" -> SymbolSet *: an address kept on the
                                           stack (unoptimized C spills its arguments) */
    /* "function:register" -> Str *: the function passes the address its caller gave it in
       that register to this call outside the project ("f -> SDL_PollEvent"). */
    Map forwards;
    bool has_new_forward;               /* found in this pass: walk again */
} Collector;

/* Registers that may carry an argument into a function (Win64 and SysV), and the names of
   what they hold at its entry. */
static const int PARAMETERS[] = { REG_RCX, REG_RDX, REG_R8, REG_R9, REG_RDI, REG_RSI };
static const char *const PARAMETER_NAMES[] = { "@rcx", "@rdx", "@r8", "@r9", "@rdi", "@rsi" };
constexpr size_t PARAMETER_COUNT = sizeof PARAMETERS / sizeof PARAMETERS[0];

static int symbol_bit(Collector *collector, Str name);

static void reset_function(Collector *collector) {
    collector->name_count = 0;
    memset(collector->carried, 0, sizeof collector->carried);
    memset(collector->pointing, 0, sizeof collector->pointing);
    collector->tables = 0;
    map_init(&collector->slots, collector->arena);
    for (int i = 0; i < GPR_COUNT; i++) {
        collector->load_bit[i] = -1;
    }
    /* an address the caller passed in an argument register (followed like a variable's) */
    for (size_t i = 0; i < PARAMETER_COUNT && collector->owner != nullptr; i++) {
        int bit = symbol_bit(collector, str_from_cstr(PARAMETER_NAMES[i]));
        collector->pointing[PARAMETERS[i]] = (SymbolSet)1 << bit;
    }
}

static int symbol_bit(Collector *collector, Str name) {
    for (int i = 0; i < collector->name_count; i++) {
        if (str_equal(collector->names[i], name)) {
            return i;
        }
    }
    if (collector->name_count == TRACKED) {
        return -1;
    }
    collector->names[collector->name_count] = name;
    return collector->name_count++;
}

static void add_fact(Collector *collector, size_t unit, size_t statement, Str symbol,
                     uint8_t flags) {
    Str key = str_format(collector->arena, "%zu:%zu:%.*s", unit, statement, STR_PRINT(symbol));
    uintptr_t found = (uintptr_t)map_get(&collector->index, key);
    if (found != 0) {
        ((StaticFact *)vec_at(&collector->facts, found - 1))->flags |= flags;
        return;
    }
    *(StaticFact *)vec_push(&collector->facts) = (StaticFact){ unit, statement, symbol, flags,
                                                               (Str){ 0 } };
    map_put(&collector->index, key, (void *)(uintptr_t)collector->facts.count);
}

static void add_facts(Collector *collector, size_t unit, size_t statement, SymbolSet set,
                      uint8_t flags) {
    for (int i = 0; i < collector->name_count; i++) {
        if (set & (SymbolSet)1 << i) {
            add_fact(collector, unit, statement, collector->names[i], flags);
        }
    }
}

static bool is_data_symbol(const Program *program, size_t unit, Str name) {
    size_t defining = program_defined_in(program, unit, name);
    if (defining == PROGRAM_NONE) {
        return false;
    }
    const NasmSymbol *symbol = map_get(&program_unit(program, defining)->table->symbols, name);
    return symbol != nullptr && nasm_symbol_is_data(symbol);
}

static int gpr_family(const NasmRegister *reg) {
    if (reg == nullptr || reg->bank != NASM_BANK_GPR) {
        return REG_NONE;
    }
    int family = regset_family(reg);
    return family < GPR_COUNT ? family : REG_NONE;
}

/* The variables named in a memory operand; those past TRACKED get their facts at once. */
static SymbolSet operand_symbols(Collector *collector, size_t unit, size_t statement,
                                 const NasmOperand *operand, uint8_t flags) {
    const NasmExpr *displacement = operand->memory.displacement;
    if (displacement == nullptr || displacement->root == nullptr) {
        return 0;
    }
    Vec names = nasm_node_symbols(collector->arena, displacement->root);
    SymbolSet set = 0;
    for (size_t i = 0; i < names.count; i++) {
        Str name = *(Str *)vec_at(&names, i);
        if (!is_data_symbol(collector->program, unit, name)) {
            continue;
        }
        if (flags != 0) {
            add_fact(collector, unit, statement, name, flags);
        }
        int bit = symbol_bit(collector, name);
        set |= bit >= 0 ? (SymbolSet)1 << bit : 0;
    }
    return set;
}

/* Whether the conditional jump at `statement` keeps or ends a loop: it jumps back, or
   forward to just after a jmp that goes back to it or before it. */
static bool is_loop_jump(const Program *program, size_t unit, size_t statement) {
    Target target = program_target(program, unit, program_instruction(program, unit, statement));
    if (target.unit != unit || target.statement == PROGRAM_NONE) {
        return false;
    }
    if (target.statement <= statement) {
        return true;
    }
    size_t before = program_previous_instruction(program, unit, target.statement);
    if (before == PROGRAM_NONE) {
        return false;
    }
    const NasmOperation *back = program_instruction(program, unit, before);
    if (!str_equal(back->word, STR_LIT("jmp"))) {
        return false;
    }
    Target again = program_target(program, unit, back);
    return again.unit == unit && again.statement != PROGRAM_NONE && again.statement <= statement;
}

static bool is_cx_jump(Str mnemonic) {
    return str_starts_with(mnemonic, STR_LIT("loop")) || str_equal(mnemonic, STR_LIT("jcxz"))
           || str_equal(mnemonic, STR_LIT("jecxz"));
}

static bool is_zero_idiom(const NasmOperation *instruction) {
    if (instruction->operand_count != 2
        || !mnemonic_in(instruction->word, (const char *const[]){ "xor", "sub", nullptr })) {
        return false;
    }
    int first = effects_operand_family(&instruction->operands[0]);
    return first != REG_NONE && first == effects_operand_family(&instruction->operands[1]);
}

/* The data symbols of an expression, as bits (an immediate `mov rcx, x` takes x's address). */
static SymbolSet expression_symbols(Collector *collector, size_t unit, const NasmExpr *expr) {
    if (expr == nullptr || expr->root == nullptr) {
        return 0;
    }
    Vec names = nasm_node_symbols(collector->arena, expr->root);
    SymbolSet set = 0;
    for (size_t i = 0; i < names.count; i++) {
        Str name = *(Str *)vec_at(&names, i);
        int bit = is_data_symbol(collector->program, unit, name) ? symbol_bit(collector, name) : -1;
        set |= bit >= 0 ? (SymbolSet)1 << bit : 0;
    }
    return set;
}

Str facts_outside_callee(Arena *arena, const Program *program, size_t unit,
                         const NasmOperation *instruction) {
    /* a jmp there is a tail call */
    if (!str_equal(instruction->word, STR_LIT("call"))
        && !str_equal(instruction->word, STR_LIT("jmp"))) {
        return (Str){ 0 };
    }
    Target target = program_target(program, unit, instruction);
    if (target.kind == TARGET_EXTERNAL) {
        return target.name;
    }
    if (target.kind != TARGET_INDIRECT || instruction->operand_count != 1
        || instruction->operands[0].kind != NASM_OPERAND_MEMORY) {
        return (Str){ 0 };
    }
    const NasmExpr *displacement = instruction->operands[0].memory.displacement;
    if (displacement == nullptr || displacement->root == nullptr) {
        return (Str){ 0 };
    }
    Vec names = nasm_node_symbols(arena, displacement->root);
    for (size_t i = 0; i < names.count; i++) {
        Str name = *(Str *)vec_at(&names, i);
        if (str_starts_with(name, STR_LIT("__imp_"))) {
            return str_slice(name, 6, name.length);
        }
    }
    return (Str){ 0 };
}

/* The key of a stack slot ([rbp-8], [rsp+40]: base rbp or rsp, no index, no symbol), or an
   empty Str. */
static Str slot_key(const NasmOperand *operand) {
    if (operand->kind != NASM_OPERAND_MEMORY || operand->memory.index != nullptr
        || operand->memory.base == nullptr) {
        return (Str){ 0 };
    }
    int base = gpr_family(operand->memory.base);
    if (base != REG_RBP && base != REG_RSP) {
        return (Str){ 0 };
    }
    for (size_t i = 0; i < operand->text.length; i++) {
        if (operand->text.data[i] == '[') {
            return str_slice(operand->text, i, operand->text.length);
        }
    }
    return (Str){ 0 };
}

/* What the register written by `instruction` points to afterwards: lea of a variable (or
   from a register that pointed to one), a copy, an immediate address, or the same pointer
   moved by a constant. */
static SymbolSet points_after(Collector *collector, size_t unit, const NasmOperation *instruction,
                              int family, SymbolSet lea_points) {
    Str mnemonic = instruction->word;
    if (str_equal(mnemonic, STR_LIT("lea"))) {
        return lea_points;
    }
    if (instruction->operand_count != 2) {
        return 0;
    }
    const NasmOperand *source = &instruction->operands[1];
    if (str_equal(mnemonic, STR_LIT("mov"))) {
        if (source->kind == NASM_OPERAND_REGISTER) {
            int from = gpr_family(&source->reg);
            return from != REG_NONE ? collector->pointing[from] : 0;
        }
        Str slot = slot_key(source);
        if (slot.length > 0) {
            const SymbolSet *kept = map_get(&collector->slots, slot);
            return kept != nullptr ? *kept : 0;
        }
        return source->kind == NASM_OPERAND_IMMEDIATE
                   ? expression_symbols(collector, unit, &source->expr)
                   : 0;
    }
    if (mnemonic_in(mnemonic, (const char *const[]){ "add", "sub", nullptr })
        && source->kind == NASM_OPERAND_IMMEDIATE) {
        return collector->pointing[family];
    }
    return 0;
}

/* The variables whose address `set` holds go to `callee` outside the project: a PASSED fact
   for each, and for an address the function itself received, a forward of the function. */
static void passes(Collector *collector, size_t unit, size_t statement, SymbolSet set,
                   Str callee) {
    for (int i = 0; i < collector->name_count; i++) {
        if ((set & (SymbolSet)1 << i) == 0) {
            continue;
        }
        Str name = collector->names[i];
        if (!str_starts_with(name, STR_LIT("@"))) {
            add_fact(collector, unit, statement, name, FACT_PASSED);
            Str key = str_format(collector->arena, "%zu:%zu:%.*s", unit, statement,
                                 STR_PRINT(name));
            StaticFact *fact = vec_at(&collector->facts,
                                      (uintptr_t)map_get(&collector->index, key) - 1);
            fact->callee = fact->callee.length > 0 ? fact->callee : callee;
            continue;
        }
        for (size_t p = 0; p < PARAMETER_COUNT && collector->owner != nullptr; p++) {
            if (!str_equal(name, str_from_cstr(PARAMETER_NAMES[p]))) {
                continue;
            }
            Str key = str_format(collector->arena, "%p:%zu", (const void *)collector->owner, p);
            if (map_get(&collector->forwards, key) == nullptr) {
                Str *kept = arena_alloc(collector->arena, sizeof *kept);
                *kept = callee;
                map_put(&collector->forwards, key, kept);
                collector->has_new_forward = true;
            }
        }
    }
}

static void visit(Collector *collector, size_t unit, size_t statement,
                  const NasmOperation *instruction) {
    const Program *program = collector->program;
    Str mnemonic = instruction->word;
    bool is_lea = str_equal(mnemonic, STR_LIT("lea"));
    SymbolSet loaded = 0;           /* variables whose memory it reads */
    SymbolSet addressed = 0;        /* what its address registers carry */
    RegSet address_registers = 0;
    RegSet operand_registers = 0;
    bool takes_table = false;       /* lea of a variable's address, nothing carried */
    SymbolSet stored = 0;           /* variables a plain store (mov) writes */
    bool sets_condition = false;    /* its flags decide the next conditional jump */
    SymbolSet lea_points = 0;       /* lea: the variables its result points into */
    for (size_t i = 0; i < instruction->operand_count; i++) {
        const NasmOperand *operand = &instruction->operands[i];
        if (operand->kind == NASM_OPERAND_REGISTER) {
            int family = gpr_family(&operand->reg);
            operand_registers |= family != REG_NONE ? regset_of(family) : 0;
            continue;
        }
        if (operand->kind != NASM_OPERAND_MEMORY) {
            continue;
        }
        bool writes = !is_lea && access_writes_memory(instruction, i);
        bool reads = !is_lea && (!writes || !mnemonic_in(mnemonic, PURE_WRITE));
        uint8_t flags = (uint8_t)((reads ? FACT_READ : 0) | (writes ? FACT_WRITE : 0));
        SymbolSet named = operand_symbols(collector, unit, statement, operand, flags);
        loaded |= reads ? named : 0;
        stored |= writes && !reads ? named : 0;
        int index = gpr_family(operand->memory.index);
        int base = gpr_family(operand->memory.base);
        /* lea only computes the address: its registers go into the result (an index or
           a pointer use comes where the result reaches memory), not a use here */
        if (index != REG_NONE) {
            if (!is_lea) {
                add_facts(collector, unit, statement, collector->carried[index], FACT_INDEX);
            }
            addressed |= collector->carried[index];
            address_registers |= regset_of(index);
        }
        /* [rdx + rax] with rax = lea of a table (how compiled C indexes an array): rdx is
           an index, as in [table + rdx] */
        bool beside_table = named != 0
                            || (index != REG_NONE && regset_has(collector->tables, index));
        if (base != REG_NONE) {
            if (!is_lea) {
                add_facts(collector, unit, statement, collector->carried[base],
                          beside_table ? FACT_INDEX : FACT_POINTER);
            }
            addressed |= collector->carried[base];
            address_registers |= regset_of(base);
        }
        takes_table = is_lea && named != 0 && index == REG_NONE
                      && (base == REG_NONE || collector->carried[base] == 0);
        if (is_lea) {
            lea_points = named | (base != REG_NONE ? collector->pointing[base] : 0);
        }
    }
    Str outside = facts_outside_callee(collector->arena, program, unit, instruction);
    if (outside.length > 0) {
        /* rdi and rsi too: an external name may be a SysV wrapper (the C code a project
           written in SysV calls to reach a Win64 library) */
        for (size_t i = 0; i < PARAMETER_COUNT; i++) {
            passes(collector, unit, statement, collector->pointing[PARAMETERS[i]], outside);
        }
    } else if (str_equal(mnemonic, STR_LIT("call")) || str_equal(mnemonic, STR_LIT("jmp"))) {
        /* a project function that passes what it got on to code outside the project */
        Target target = program_target(program, unit, instruction);
        for (size_t i = 0; i < PARAMETER_COUNT && target.kind == TARGET_FUNCTION; i++) {
            Str key = str_format(collector->arena, "%p:%zu", (const void *)target.function, i);
            const Str *callee = map_get(&collector->forwards, key);
            if (callee != nullptr) {
                Str chain = str_format(collector->arena, "%.*s \u2192 %.*s",
                                       STR_PRINT(target.function->name), STR_PRINT(*callee));
                passes(collector, unit, statement, collector->pointing[PARAMETERS[i]], chain);
            }
        }
    }

    /* Where the result comes from: the memory read, the registers read as values. */
    Effects effects = effects_of(instruction);
    RegSet value_registers = effects.reads & ~(address_registers & ~operand_registers);
    SymbolSet value = loaded | (is_lea ? addressed : 0);
    for (int family = 0; family < GPR_COUNT; family++) {
        value |= regset_has(value_registers, family) ? collector->carried[family] : 0;
    }
    if (is_zero_idiom(instruction)) {
        value = 0;
    }

    if (is_cx_jump(mnemonic)) {
        uint8_t flags = FACT_CONDITION | (is_loop_jump(program, unit, statement) ? FACT_LOOP : 0);
        add_facts(collector, unit, statement, collector->carried[REG_RCX], flags);
    } else if (!mnemonic_in(mnemonic, NO_FLAGS) && !mnemonic_is_conditional_jump(mnemonic)) {
        size_t next = program_next_instruction(program, unit, statement);
        const NasmOperation *jump = next != PROGRAM_NONE ? program_instruction(program, unit, next)
                                                         : nullptr;
        if (jump != nullptr && mnemonic_is_conditional_jump(jump->word)
            && !is_cx_jump(jump->word)) {
            uint8_t flags = FACT_CONDITION | (is_loop_jump(program, unit, next) ? FACT_LOOP : 0);
            add_facts(collector, unit, statement, value, flags);
            sets_condition = true;
        }
    }

    /* a loaded value used as an address or a condition is more than half of an update */
    for (int family = 0; family < GPR_COUNT; family++) {
        if (regset_has(address_registers, family)
            || (sets_condition && regset_has(value_registers, family))) {
            collector->load_bit[family] = -1;
        }
    }
    /* x = x + 1 in three instructions: the load is part of an update, like inc [x] */
    for (int family = 0; family < GPR_COUNT && stored != 0; family++) {
        int bit = collector->load_bit[family];
        if (regset_has(value_registers, family) && bit >= 0 && stored == (SymbolSet)1 << bit) {
            add_fact(collector, unit, collector->load_statement[family], collector->names[bit],
                     FACT_WRITE);
        }
    }
    int load_bit = -1;              /* a plain load of one variable */
    size_t load_from = statement;
    if (loaded != 0 && (loaded & (loaded - 1)) == 0 && value == loaded && !is_lea) {
        load_bit = __builtin_ctzll(loaded);
    }
    for (int family = 0; family < GPR_COUNT && load_bit < 0 && loaded == 0; family++) {
        /* the register changed only by itself and constants keeps its load */
        int bit = collector->load_bit[family];
        if (bit >= 0 && regset_has(value_registers, family)
            && value == (SymbolSet)1 << bit) {
            load_bit = bit;
            load_from = collector->load_statement[family];
        }
    }
    /* mov [rbp-8], rdi: the slot keeps what the register points to */
    if (str_equal(mnemonic, STR_LIT("mov")) && instruction->operand_count == 2) {
        Str slot = slot_key(&instruction->operands[0]);
        int from = instruction->operands[1].kind == NASM_OPERAND_REGISTER
                       ? gpr_family(&instruction->operands[1].reg)
                       : REG_NONE;
        if (slot.length > 0) {
            SymbolSet *kept = arena_alloc(collector->arena, sizeof *kept);
            *kept = from != REG_NONE ? collector->pointing[from] : 0;
            map_put(&collector->slots, slot, kept);
        }
    }
    SymbolSet points[GPR_COUNT];
    for (int i = 0; i < effects.write_count; i++) {
        int family = effects.writes[i];
        if (family >= 0 && family < GPR_COUNT) {
            points[family] = points_after(collector, unit, instruction, family, lea_points);
        }
    }
    if (str_equal(mnemonic, STR_LIT("call"))) {
        static const int VOLATILE[] = { REG_RAX, REG_RCX, REG_RDX, REG_R8, REG_R9, REG_R10,
                                        REG_R11 };
        for (size_t i = 0; i < sizeof VOLATILE / sizeof VOLATILE[0]; i++) {
            collector->pointing[VOLATILE[i]] = 0;
        }
    }
    for (int i = 0; i < effects.write_count; i++) {
        int family = effects.writes[i];
        if (family >= 0 && family < GPR_COUNT) {
            collector->pointing[family] = points[family];
            collector->load_bit[family] = load_bit;
            collector->load_statement[family] = load_from;
            SymbolSet kept = regset_has(effects.partial, family) ? collector->carried[family] : 0;
            collector->carried[family] = kept | value;
            collector->tables = takes_table ? collector->tables | regset_of(family)
                                            : collector->tables & ~regset_of(family);
        }
    }
}

/* One walk of every function of the program. */
static void collect_pass(Collector *collector) {
    const Program *program = collector->program;
    for (size_t unit = 0; unit < program->units.count; unit++) {
        const ProgramUnit *code = program_unit(program, unit);
        for (size_t s = 0; s < code->sections.count; s++) {
            const ProgramSection *section = vec_at(&code->sections, s);
            collector->owner = nullptr;
            reset_function(collector);
            for (size_t i = 0; i < section->statements.count; i++) {
                size_t statement = *(size_t *)vec_at(&section->statements, i);
                const NasmOperation *instruction = program_instruction(program, unit, statement);
                if (instruction == nullptr) {
                    continue;
                }
                const Function *function = program_owner(program, unit, statement);
                if (function != collector->owner) {
                    collector->owner = function;
                    reset_function(collector);
                }
                visit(collector, unit, statement, instruction);
            }
        }
    }
}

constexpr int MAX_PASSES = 4;   /* a function's forwards are known after it is walked: a
                                   call before it needs another pass (wrappers of wrappers) */

Vec facts_collect(Arena *arena, const Program *program) {
    Collector collector = { .arena = arena, .program = program };
    vec_init(&collector.facts, arena, sizeof(StaticFact));
    map_init(&collector.index, arena);
    map_init(&collector.forwards, arena);
    for (int pass = 0; pass < MAX_PASSES; pass++) {
        collector.has_new_forward = false;
        collect_pass(&collector);
        if (!collector.has_new_forward) {
            break;
        }
    }
    return collector.facts;
}
