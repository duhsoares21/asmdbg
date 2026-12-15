/*
 * analysis/memory.c — resolving memory operands (symbol + offset, struc field, indexed array)
 * and the local flow just before an access (what set its base and index registers).
 */
#include "analysis/memory.h"

#include "analysis/access.h"
#include "analysis/mnemonics.h"

/* Integer instructions whose operand size comes from their operands (the base of MEM004). */
static const char *const INT_SIZED[] = {
    "mov", "add", "sub", "adc", "sbb", "and", "or", "xor", "cmp", "test", "inc", "dec", "neg",
    "not", "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "bt", "bts", "btr", "btc",
    "mul", "div", "idiv", "imul", "xadd", "cmpxchg", nullptr,
};

static const char *const SHIFTS[] = {
    "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", nullptr,
};

static const char *const COMPARES[] = { "cmp", "test", nullptr };

typedef struct {
    const Program *program;
    Arena *arena;
    Map written;                /* names of symbols some instruction writes */
} MemoryRules;

/* ------------------------------------------------------------------ resolution */

typedef struct {
    int sign;
    const NasmNode *node;
} Term;

/* The signed terms of a sum. */
static void split_terms(const NasmNode *node, int sign, Vec *terms) {
    bool is_sign = node->text.length == 1 && (node->text.data[0] == '+'
                                              || node->text.data[0] == '-');
    if (node->kind == NASM_NODE_BINARY && is_sign) {
        split_terms(node->binary.left, sign, terms);
        split_terms(node->binary.right, node->text.data[0] == '+' ? sign : -sign, terms);
    } else if (node->kind == NASM_NODE_UNARY && is_sign) {
        split_terms(node->unary.operand, node->text.data[0] == '+' ? sign : -sign, terms);
    } else {
        *(Term *)vec_push(terms) = (Term){ sign, node };
    }
}

static Vec terms_of(Arena *arena, const NasmExpr *expr) {
    Vec terms;
    vec_init(&terms, arena, sizeof(Term));
    split_terms(expr->root, 1, &terms);
    return terms;
}

static bool node_constant(const MemoryRules *rules, size_t unit, const NasmNode *node,
                          int64_t *value) {
    NasmExpr expr = { .root = node };
    return program_constant(rules->program, unit, &expr, value);
}

/* The symbols of a memory operand's displacement, left to right. */
static Vec memory_symbols(const MemoryRules *rules, const NasmMemory *memory) {
    if (memory->displacement == nullptr || memory->displacement->root == nullptr) {
        Vec none;
        vec_init(&none, rules->arena, sizeof(Str));
        return none;
    }
    return nasm_node_symbols(rules->arena, memory->displacement->root);
}

/* The label `name` as seen from `unit`, or nullptr. */
static const NasmSymbol *data_symbol(const MemoryRules *rules, size_t unit, Str name) {
    size_t defining = program_defined_in(rules->program, unit, name);
    if (defining == PROGRAM_NONE) {
        return nullptr;
    }
    const NasmSymbol *symbol = map_get(&program_unit(rules->program, defining)->table->symbols,
                                       name);
    return symbol != nullptr && symbol->kind == NASM_SYMBOL_LABEL ? symbol : nullptr;
}

static bool in_real_section(const NasmSymbol *symbol) {
    return symbol->section.length > 0 && !str_equal(symbol->section, NASM_ABSOLUTE_SECTION);
}

/* The struc and field of "Struc.field", in the first unit that has them. */
static bool struc_field(const MemoryRules *rules, Str name, const NasmStruc **struc,
                        const NasmField **field) {
    size_t dot = name.length;
    while (dot > 0 && name.data[dot - 1] != '.') {
        dot -= 1;
    }
    Str base = dot > 0 ? str_slice(name, 0, dot - 1) : (Str){ 0 };
    Str field_name = str_slice(name, dot, name.length);
    const Program *program = rules->program;
    for (size_t u = 0; u < program->units.count; u++) {
        const NasmStruc *found = map_get(&program_unit(program, u)->table->strucs, base);
        if (found == nullptr) {
            continue;
        }
        for (size_t f = 0; f < found->fields.count; f++) {
            const NasmField *candidate = vec_at(&found->fields, f);
            if (str_equal(candidate->name, field_name)) {
                *struc = found;
                *field = candidate;
                return true;
            }
        }
    }
    return false;
}

static bool has_register(const NasmMemory *memory) {
    return memory->base != nullptr || memory->index != nullptr;
}

/* The struc field the displacement names plus constants (the offset inside the field,
   modulo the struc size); false when there is no field or a term is not constant. */
static bool field_target(const MemoryRules *rules, size_t unit, const NasmMemory *memory,
                         const NasmStruc **struc, const NasmField **field, int64_t *offset) {
    if (memory->displacement == nullptr) {
        return false;
    }
    bool found = false;
    int64_t extra = 0;
    Vec terms = terms_of(rules->arena, memory->displacement);
    for (size_t t = 0; t < terms.count; t++) {
        const Term *term = vec_at(&terms, t);
        if (term->node->kind == NASM_NODE_SYMBOL && !found && term->sign > 0
            && struc_field(rules, term->node->text, struc, field)) {
            found = true;
            continue;
        }
        int64_t value;
        if (!node_constant(rules, unit, term->node, &value)) {
            return false;
        }
        extra += term->sign * value;
    }
    if (!found) {
        return false;
    }
    if ((*struc)->size > 0) {
        /* Multiples of the struc size are another element of an array. */
        extra = ((extra % (*struc)->size) + (*struc)->size) % (*struc)->size;
    }
    *offset = extra;
    return true;
}

/* The data symbol and constant offset of an address that is symbol + constant. */
static bool symbol_target(const MemoryRules *rules, size_t unit, const NasmMemory *memory,
                          const NasmSymbol **symbol, int64_t *offset) {
    if (memory->displacement == nullptr || has_register(memory)) {
        return false;
    }
    *symbol = nullptr;
    *offset = 0;
    Vec terms = terms_of(rules->arena, memory->displacement);
    for (size_t t = 0; t < terms.count; t++) {
        const Term *term = vec_at(&terms, t);
        if (term->node->kind == NASM_NODE_SYMBOL) {
            const NasmSymbol *found = data_symbol(rules, unit, term->node->text);
            if (found != nullptr && in_real_section(found) && term->sign > 0
                && *symbol == nullptr) {
                *symbol = found;
                continue;
            }
        }
        int64_t value;
        if (!node_constant(rules, unit, term->node, &value)) {
            return false;
        }
        *offset += term->sign * value;
    }
    return *symbol != nullptr && (*symbol)->has_size;
}

/* The innermost label of the same section that contains the offset `address`. */
static const NasmSymbol *containing(const MemoryRules *rules, size_t unit,
                                    const NasmSymbol *symbol, int64_t address) {
    size_t defining = program_defined_in(rules->program, unit, symbol->name);
    if (defining == PROGRAM_NONE) {
        return nullptr;
    }
    const Map *symbols = &program_unit(rules->program, defining)->table->symbols;
    const NasmSymbol *best = nullptr;
    for (size_t s = 0; s < symbols->entries.count; s++) {
        const NasmSymbol *candidate = ((MapEntry *)vec_at(&symbols->entries, s))->value;
        if (candidate->kind != NASM_SYMBOL_LABEL || !str_equal(candidate->section, symbol->section)
            || !candidate->has_value || !candidate->has_size || candidate->size == 0) {
            continue;
        }
        if (candidate->value <= address && address < candidate->value + candidate->size
            && (best == nullptr || candidate->value > best->value)) {
            best = candidate;
        }
    }
    return best;
}

/* ------------------------------------------------------------------ local flow */

static bool is_jump_target(const MemoryRules *rules, size_t unit, size_t statement) {
    return program_unit(rules->program, unit)->is_jump_target[statement];
}

/* The statements before `statement` (most recent first) that surely run right before it:
   stops at a jump target (another path comes in there) and at jmp, call and ret. */
static Vec window(const MemoryRules *rules, size_t unit, size_t statement, size_t length) {
    Vec out;
    vec_init(&out, rules->arena, sizeof(size_t));
    const ProgramUnit *view = program_unit(rules->program, unit);
    ProgramPlace place = view->places[statement];
    if (place.section == PROGRAM_NONE || is_jump_target(rules, unit, statement)) {
        return out;
    }
    const Vec *order = &((ProgramSection *)vec_at(&view->sections, place.section))->statements;
    size_t from = place.position > length ? place.position - length : 0;
    for (size_t k = place.position; k-- > from;) {
        size_t j = *(size_t *)vec_at(order, k);
        const NasmOperation *op = program_instruction(rules->program, unit, j);
        if (op != nullptr && (str_equal(op->word, STR_LIT("jmp"))
                              || str_equal(op->word, STR_LIT("call"))
                              || str_starts_with(op->word, STR_LIT("ret")))) {
            break;
        }
        *(size_t *)vec_push(&out) = j;
        if (is_jump_target(rules, unit, j)) {
            break;
        }
    }
    return out;
}

static Str family_of(const NasmRegister *reg) {
    return nasm_register_family(reg);
}

/* Whether the first operand is a register of the family `family`. */
static bool writes_family(const NasmOperation *op, Str family) {
    return op->operand_count > 0 && op->operands[0].kind == NASM_OPERAND_REGISTER
           && str_equal(family_of(&op->operands[0].reg), family);
}

/* An instruction that multiplies an index by a constant: its destination and the factor. */
static bool scaling(const MemoryRules *rules, size_t unit, const NasmOperation *op,
                    Str *destination, int64_t *factor) {
    size_t count = op->operand_count;
    if (count == 0 || op->operands[0].kind != NASM_OPERAND_REGISTER
        || op->operands[0].reg.bank != NASM_BANK_GPR) {
        return false;
    }
    *destination = family_of(&op->operands[0].reg);
    Str m = op->word;
    const NasmOperand *last = &op->operands[count - 1];
    int64_t value;
    if (str_equal(m, STR_LIT("imul")) && count >= 2 && last->kind == NASM_OPERAND_IMMEDIATE) {
        if (!node_constant(rules, unit, last->expr.root, &value) || value <= 0) {
            return false;
        }
        *factor = value;
        return true;
    }
    if ((str_equal(m, STR_LIT("shl")) || str_equal(m, STR_LIT("sal"))) && count == 2
        && op->operands[1].kind == NASM_OPERAND_IMMEDIATE) {
        if (!node_constant(rules, unit, op->operands[1].expr.root, &value) || value < 0
            || value >= 32) {
            return false;
        }
        *factor = (int64_t)1 << value;
        return true;
    }
    if (str_equal(m, STR_LIT("lea")) && count == 2 && op->operands[1].kind == NASM_OPERAND_MEMORY) {
        const NasmMemory *source = &op->operands[1].memory;
        if (source->displacement != nullptr || source->index == nullptr) {
            return false;
        }
        if (source->base == nullptr) {
            *factor = source->scale;
            return true;
        }
        if (str_equal(family_of(source->base), family_of(source->index))) {
            *factor = source->scale + 1;
            return true;
        }
    }
    return false;
}

/* The name of the single data symbol `lea reg, [symbol]` loads: the base of an array. */
static bool lea_symbol(const MemoryRules *rules, size_t unit, const NasmOperation *op,
                       bool needs_one, Str *name) {
    if (!str_equal(op->word, STR_LIT("lea")) || op->operand_count < 2
        || op->operands[1].kind != NASM_OPERAND_MEMORY) {
        return false;
    }
    Vec names = memory_symbols(rules, &op->operands[1].memory);
    if (needs_one) {
        if (names.count != 1) {
            return false;
        }
        *name = *(Str *)vec_at(&names, 0);
        return true;
    }
    for (size_t n = 0; n < names.count; n++) {
        Str candidate = *(Str *)vec_at(&names, n);
        if (data_symbol(rules, unit, candidate) != nullptr) {
            *name = candidate;
            return true;
        }
    }
    return false;
}

/* [base + index]: the array lea put in the base, and the stride proven for the index. */
static bool indexed_array(const MemoryRules *rules, size_t unit, size_t statement,
                          const NasmMemory *memory, const NasmSymbol **array, int64_t *stride) {
    if (memory->base == nullptr || memory->index == nullptr) {
        return false;
    }
    Str base = family_of(memory->base);
    Str index = family_of(memory->index);
    bool has_stride = memory->scale > 1;
    *stride = memory->scale;
    bool index_scaled = has_stride;
    Str base_name = { 0 };
    Vec recent = window(rules, unit, statement, 16);
    for (size_t r = 0; r < recent.count; r++) {
        const NasmOperation *op = program_instruction(rules->program, unit,
                                                      *(size_t *)vec_at(&recent, r));
        if (op == nullptr) {
            continue;
        }
        Str scaled;
        int64_t factor;
        bool is_scaling = scaling(rules, unit, op, &scaled, &factor);
        if (op->operand_count > 0 && op->operands[0].kind == NASM_OPERAND_REGISTER) {
            Str destination = family_of(&op->operands[0].reg);
            bool is_base_setup = str_equal(op->word, STR_LIT("lea"))
                                 && str_equal(destination, base) && !is_scaling;
            bool is_index_setup = is_scaling && str_equal(destination, index);
            if (str_equal(destination, base) && !is_base_setup) {
                return false;
            }
            if (str_equal(destination, index) && !index_scaled && !is_index_setup) {
                return false;
            }
        }
        if (is_scaling && str_equal(scaled, index) && !index_scaled) {
            *stride = factor;
            has_stride = true;
            index_scaled = true;
        }
        Str name;
        if (op->operand_count == 2 && writes_family(op, base)
            && lea_symbol(rules, unit, op, true, &name)
            && data_symbol(rules, unit, name) != nullptr) {
            base_name = name;
            break;
        }
    }
    if (base_name.length == 0) {
        return false;
    }
    const NasmSymbol *symbol = data_symbol(rules, unit, base_name);
    if (symbol == nullptr || symbol->unit == 0) {
        return false;
    }
    if (!has_stride) {
        *stride = symbol->unit;
    }
    *array = symbol;
    return true;
}

static bool same_register(const NasmRegister *a, const NasmRegister *b) {
    if (a == nullptr || b == nullptr) {
        return a == b;
    }
    return str_equal(nasm_register_name(a), nasm_register_name(b));
}

static bool same_symbols(const Vec *a, const Vec *b) {
    if (a->count != b->count) {
        return false;
    }
    for (size_t i = 0; i < a->count; i++) {
        if (!str_equal(*(Str *)vec_at(a, i), *(Str *)vec_at(b, i))) {
            return false;
        }
    }
    return true;
}

typedef struct {
    const NasmMemory *origin;   /* where the register was loaded from, or nullptr */
    bool adjusted;              /* went through dec, inc, sub or add of a constant */
    bool guarded;               /* a cmp or test of it (or of its source) on the way */
} Origin;

static bool compares_register(const NasmOperation *op, Str family) {
    if (!mnemonic_in(op->word, COMPARES)) {
        return false;
    }
    for (size_t k = 0; k < op->operand_count; k++) {
        if (op->operands[k].kind == NASM_OPERAND_REGISTER
            && str_equal(family_of(&op->operands[k].reg), family)) {
            return true;
        }
    }
    return false;
}

/* How the register `family` got its value in the block that leads to `statement`. */
static Origin origin_of(const MemoryRules *rules, size_t unit, size_t statement, Str family) {
    static const char *const LOADS[] = { "mov", "movzx", "movsx", "movsxd", nullptr };
    Origin origin = { 0 };
    Vec recent = window(rules, unit, statement, 24);
    for (size_t r = 0; r < recent.count; r++) {
        const NasmOperation *op = program_instruction(rules->program, unit,
                                                      *(size_t *)vec_at(&recent, r));
        if (op == nullptr || op->operand_count == 0) {
            continue;
        }
        Str m = op->word;
        if (compares_register(op, family)) {
            origin.guarded = true;
        }
        if (!writes_family(op, family) || mnemonic_in(m, COMPARES)) {
            continue;
        }
        bool adds_constant = (str_equal(m, STR_LIT("sub")) || str_equal(m, STR_LIT("add")))
                             && op->operand_count == 2
                             && op->operands[1].kind == NASM_OPERAND_IMMEDIATE;
        if (str_equal(m, STR_LIT("dec")) || str_equal(m, STR_LIT("inc")) || adds_constant) {
            origin.adjusted = true;
            continue;
        }
        Str scaled;
        int64_t factor;
        if (scaling(rules, unit, op, &scaled, &factor)) {
            continue;
        }
        if (mnemonic_in(m, LOADS) && op->operand_count == 2
            && op->operands[1].kind == NASM_OPERAND_MEMORY) {
            origin.origin = &op->operands[1].memory;
            /* A cmp of the same memory before the load protects too. */
            Vec loaded = memory_symbols(rules, origin.origin);
            for (size_t k = r + 1; k < recent.count; k++) {
                const NasmOperation *other = program_instruction(rules->program, unit,
                                                                 *(size_t *)vec_at(&recent, k));
                if (other == nullptr || !mnemonic_in(other->word, COMPARES)) {
                    continue;
                }
                for (size_t o = 0; o < other->operand_count; o++) {
                    const NasmOperand *operand = &other->operands[o];
                    if (operand->kind != NASM_OPERAND_MEMORY) {
                        continue;
                    }
                    Vec compared = memory_symbols(rules, &operand->memory);
                    if (same_symbols(&compared, &loaded)
                        && same_register(operand->memory.base, origin.origin->base)
                        && same_register(operand->memory.index, origin.origin->index)) {
                        origin.guarded = true;
                    }
                }
            }
        }
        break;
    }
    return origin;
}

/* ------------------------------------------------------------------ MEM011, MEM010, DIV001 */

/* MEM011: the message, or empty. */
static Str unchecked_index(const MemoryRules *rules, size_t unit, size_t statement,
                           const NasmMemory *memory) {
    Arena *arena = rules->arena;
    if (memory->index == nullptr) {
        return (Str){ 0 };
    }
    Str index = family_of(memory->index);
    if (str_equal(index, STR_LIT("rsp")) || str_equal(index, STR_LIT("rbp"))) {
        return (Str){ 0 };
    }
    Str table = { 0 };
    if (memory->displacement != nullptr && memory->base == nullptr) {
        Vec names = memory_symbols(rules, memory);
        for (size_t n = 0; n < names.count && table.length == 0; n++) {
            Str name = *(Str *)vec_at(&names, n);
            if (data_symbol(rules, unit, name) != nullptr) {
                table = name;
            }
        }
    } else if (memory->base != nullptr) {
        Str base = family_of(memory->base);
        Vec recent = window(rules, unit, statement, 16);
        for (size_t r = 0; r < recent.count; r++) {
            const NasmOperation *op = program_instruction(rules->program, unit,
                                                          *(size_t *)vec_at(&recent, r));
            if (op != nullptr && writes_family(op, base)) {
                Str name;
                if (lea_symbol(rules, unit, op, false, &name)) {
                    table = name;
                }
                break;
            }
        }
    }
    if (table.length == 0) {
        return (Str){ 0 };
    }
    Origin origin = origin_of(rules, unit, statement, index);
    if (origin.origin == nullptr || origin.guarded) {
        return (Str){ 0 };
    }
    bool from_record = has_register(origin.origin);
    if (!from_record && !origin.adjusted) {
        return (Str){ 0 };
    }
    const NasmSymbol *symbol = data_symbol(rules, unit, table);
    Str count = { 0 };
    if (symbol != nullptr && symbol->has_size && symbol->size != 0 && memory->scale != 0) {
        count = str_format(arena, " (%lld elemento(s) de %d bytes)",
                           (long long)(symbol->size / memory->scale), memory->scale);
    }
    Str name = nasm_register_name(memory->index);
    return str_format(arena, "indice %.*s vem de um %s%s e indexa %.*s%.*s sem verificacao de "
                             "limites; um valor fora da faixa (ex.: 0 - 1 = 0xFFFFFFFF) le fora da "
                             "tabela; compare-o com o numero de elementos (cmp %.*s, N / jae erro) "
                             "antes",
                      STR_PRINT(name), from_record ? "campo/elemento de outro dado" : "variavel",
                      origin.adjusted ? " e ajustado por dec/sub" : "", STR_PRINT(table),
                      STR_PRINT(count), STR_PRINT(name));
}

static void find_written_symbols(MemoryRules *rules) {
    const Program *program = rules->program;
    map_init(&rules->written, rules->arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const Vec *statements = &program_unit(program, u)->table->statements;
        for (size_t i = 0; i < statements->count; i++) {
            const NasmOperation *op = &((NasmStatement *)vec_at(statements, i))->op;
            if (op->kind != NASM_OP_INSTRUCTION) {
                continue;
            }
            for (size_t k = 0; k < op->operand_count; k++) {
                if (op->operands[k].kind != NASM_OPERAND_MEMORY
                    || !access_writes_memory(op, k)) {
                    continue;
                }
                Vec names = memory_symbols(rules, &op->operands[k].memory);
                for (size_t n = 0; n < names.count; n++) {
                    map_put(&rules->written, *(Str *)vec_at(&names, n), (void *)1);
                }
            }
        }
    }
}

/* DIV001: the symbol a divisor comes from when it may be zero and is not tested, or empty. */
static Str unchecked_divisor(MemoryRules *rules, size_t unit, size_t statement,
                             const NasmOperation *instruction) {
    if (instruction->operand_count == 0) {
        return (Str){ 0 };
    }
    const NasmOperand *operand = &instruction->operands[0];
    const NasmMemory *source = nullptr;
    if (operand->kind == NASM_OPERAND_MEMORY) {
        source = &operand->memory;
    } else if (operand->kind == NASM_OPERAND_REGISTER && operand->reg.bank == NASM_BANK_GPR) {
        Origin origin = origin_of(rules, unit, statement, family_of(&operand->reg));
        if (origin.guarded) {
            return (Str){ 0 };
        }
        source = origin.origin;
    }
    if (source == nullptr || has_register(source)) {
        return (Str){ 0 };
    }
    Vec names = memory_symbols(rules, source);
    if (names.count != 1) {
        return (Str){ 0 };
    }
    Str name = *(Str *)vec_at(&names, 0);
    Vec recent = window(rules, unit, statement, 24);
    for (size_t r = 0; r < recent.count; r++) {
        const NasmOperation *other = program_instruction(rules->program, unit,
                                                         *(size_t *)vec_at(&recent, r));
        if (other == nullptr || !mnemonic_in(other->word, COMPARES)) {
            continue;
        }
        for (size_t o = 0; o < other->operand_count; o++) {
            if (other->operands[o].kind != NASM_OPERAND_MEMORY) {
                continue;
            }
            Vec compared = memory_symbols(rules, &other->operands[o].memory);
            for (size_t c = 0; c < compared.count; c++) {
                if (str_equal(*(Str *)vec_at(&compared, c), name)) {
                    return (Str){ 0 };
                }
            }
        }
    }
    const NasmSymbol *symbol = data_symbol(rules, unit, name);
    size_t defining = program_defined_in(rules->program, unit, name);
    bool is_mutable = map_get(&rules->written, name) != nullptr || defining == PROGRAM_NONE;
    if (symbol != nullptr && defining != PROGRAM_NONE) {
        const NasmSection *section = map_get(&program_unit(rules->program, defining)
                                                  ->table->sections,
                                             symbol->section);
        is_mutable = is_mutable || (section != nullptr && section->is_nobits);
    }
    return is_mutable ? name : (Str){ 0 };
}

/* MEM010: [base + index + Struc.field] where the index scaled by the struc size, in the block
   that leads to the access, is in another register. */
static bool mismatched_scaled_index(const MemoryRules *rules, size_t unit, size_t statement,
                                    const NasmMemory *memory, Str *array, int64_t *stride,
                                    Str *scaled_register) {
    if (memory->base == nullptr || memory->index == nullptr || memory->scale > 1) {
        return false;
    }
    Str base = family_of(memory->base);
    Vec recent = window(rules, unit, statement, 16);
    Str base_name = { 0 };
    for (size_t r = 0; r < recent.count; r++) {
        const NasmOperation *op = program_instruction(rules->program, unit,
                                                      *(size_t *)vec_at(&recent, r));
        if (op != nullptr && writes_family(op, base)) {
            Str name;
            if (op->operand_count == 2 && lea_symbol(rules, unit, op, true, &name)) {
                base_name = name;
            }
            break;
        }
    }
    if (base_name.length == 0 || data_symbol(rules, unit, base_name) == nullptr) {
        return false;
    }
    Vec strides;                /* int64_t: the sizes of the strucs of the fields named */
    vec_init(&strides, rules->arena, sizeof(int64_t));
    Vec names = memory_symbols(rules, memory);
    for (size_t n = 0; n < names.count; n++) {
        const NasmStruc *struc;
        const NasmField *field;
        if (struc_field(rules, *(Str *)vec_at(&names, n), &struc, &field)) {
            *(int64_t *)vec_push(&strides) = struc->size;
        }
    }
    if (strides.count == 0) {
        return false;
    }
    Str index = family_of(memory->index);
    bool found = false;
    for (size_t r = 0; r < recent.count; r++) {
        const NasmOperation *op = program_instruction(rules->program, unit,
                                                      *(size_t *)vec_at(&recent, r));
        Str scaled;
        int64_t factor;
        if (op == nullptr || !scaling(rules, unit, op, &scaled, &factor)) {
            continue;
        }
        bool is_struc_stride = false;
        for (size_t s = 0; s < strides.count; s++) {
            is_struc_stride |= *(int64_t *)vec_at(&strides, s) == factor;
        }
        if (!is_struc_stride) {
            continue;
        }
        if (str_equal(scaled, index)) {
            return false;   /* the index itself was scaled: a coherent access */
        }
        if (!found) {
            found = true;
            *array = base_name;
            *stride = factor;
            *scaled_register = nasm_register_name(&op->operands[0].reg);
        }
    }
    return found;
}

/* A memory operand without size that surely means a byte: a byte field, or a byte symbol. */
static bool provably_byte(const MemoryRules *rules, size_t unit, const NasmMemory *memory) {
    Vec names = memory_symbols(rules, memory);
    for (size_t n = 0; n < names.count; n++) {
        const NasmStruc *struc;
        const NasmField *field;
        if (struc_field(rules, *(Str *)vec_at(&names, n), &struc, &field)) {
            return field->unit == 1 && field->size == 1;
        }
    }
    if (!has_register(memory)) {
        for (size_t n = 0; n < names.count; n++) {
            const NasmSymbol *symbol = data_symbol(rules, unit, *(Str *)vec_at(&names, n));
            if (symbol != nullptr && in_real_section(symbol)) {
                return symbol->unit == 1;
            }
        }
    }
    return false;
}

/* ------------------------------------------------------------------ the rules */

typedef struct {
    MemoryRules *rules;
    size_t unit;
    size_t statement;
    FindingList *findings;
} Checker;

static void add(Checker *checker, const char *rule, Str message, Str subject) {
    Finding *finding = program_finding(checker->rules->program, rule, checker->unit,
                                       checker->statement, message, nullptr);
    finding->subject = subject;
    finding_list_add(checker->findings, finding);
}

/* MEM004: false when the operand was reported (the other checks are skipped). */
static bool check_size(Checker *checker, const NasmOperation *instruction, size_t k,
                       const NasmOperand *operand) {
    Str m = instruction->word;
    if (!mnemonic_in(m, INT_SIZED) || operand->size != 0) {
        return true;
    }
    bool is_sized = false;
    for (size_t o = 0; o < instruction->operand_count; o++) {
        const NasmOperand *other = &instruction->operands[o];
        if (o == k || other->kind != NASM_OPERAND_REGISTER || other->reg.bank != NASM_BANK_GPR) {
            continue;
        }
        bool is_shift_count = mnemonic_in(m, SHIFTS)
                              && str_equal(nasm_register_name(&other->reg), STR_LIT("cl"));
        is_sized |= !is_shift_count;
    }
    if (is_sized || provably_byte(checker->rules, checker->unit, &operand->memory)) {
        return true;
    }
    add(checker, "MEM004",
        str_format(checker->rules->arena, "%.*s com operando de memoria sem tamanho: o NASM monta "
                                          "como byte; use byte/word/dword/qword",
                   STR_PRINT(m)),
        (Str){ 0 });
    return false;
}

static void check_field(Checker *checker, const NasmStruc *struc, const NasmField *field,
                        int64_t offset, int width, const char *verb, const NasmOperand *operand) {
    Arena *arena = checker->rules->arena;
    Str label = str_format(arena, "%.*s.%.*s", STR_PRINT(struc->name), STR_PRINT(field->name));
    int64_t element = field->unit != 0 ? field->unit : field->size;
    if (offset + width > field->size) {
        Str where = offset != 0 ? str_format(arena, "+%lld ", (long long)offset) : (Str){ 0 };
        add(checker, "MEM006",
            str_format(arena, "%s de %d bytes no campo %.*s %.*s(campo de %lld bytes): a operacao "
                              "ultrapassa o campo e atinge o campo seguinte",
                       verb, width, STR_PRINT(label), STR_PRINT(where), (long long)field->size),
            label);
    } else if (operand->size != 0 && width < element) {
        FindingLocation place = program_location(
            checker->rules->program,
            program_site(checker->rules->program, checker->unit, checker->statement));
        add(checker, "MEM007",
            str_format(arena, "%s parcial de %d byte(s) no campo %.*s, declarado com elemento de "
                              "%lld bytes; se intencional, suprima com \"%.*s:%d\" = \"MEM007\" em "
                              "[suppress]",
                       verb, width, STR_PRINT(label), (long long)element, STR_PRINT(place.file),
                       place.line),
            label);
    }
}

static void check_symbol(Checker *checker, const NasmSymbol *symbol, int64_t offset, int width,
                         bool is_write) {
    Arena *arena = checker->rules->arena;
    const char *verb = is_write ? "escrita" : "leitura";
    if (offset == 0 && width > symbol->size) {
        add(checker, is_write ? "MEM001" : "MEM002",
            str_format(arena, "%s de %d bytes em %.*s, que tem %lld", verb, width,
                       STR_PRINT(symbol->name), (long long)symbol->size),
            symbol->name);
    } else if (offset > 0 && offset + width > symbol->size) {
        add(checker, "MEM003",
            str_format(arena, "acesso de %d bytes em %.*s+%lld passa do fim (%lld bytes)", width,
                       STR_PRINT(symbol->name), (long long)offset, (long long)symbol->size),
            symbol->name);
    } else if (offset < 0 && symbol->has_value) {
        int64_t address = symbol->value + offset;
        const NasmSymbol *inner = containing(checker->rules, checker->unit, symbol, address);
        if (inner == nullptr) {
            add(checker, "MEM003",
                str_format(arena, "acesso em %.*s%lld comeca antes de qualquer simbolo da secao",
                           STR_PRINT(symbol->name), (long long)offset),
                symbol->name);
        } else if (address + width > inner->value + inner->size) {
            add(checker, "MEM003",
                str_format(arena, "acesso de %d bytes em %.*s%lld (dentro de %.*s) passa do fim de "
                                  "%.*s (%lld bytes)",
                           width, STR_PRINT(symbol->name), (long long)offset,
                           STR_PRINT(inner->name), STR_PRINT(inner->name),
                           (long long)inner->size),
                inner->name);
        }
    }
}

static void check_operand(Checker *checker, const NasmOperation *instruction, size_t k,
                          const NasmOperand *operand) {
    MemoryRules *rules = checker->rules;
    Arena *arena = rules->arena;
    size_t unit = checker->unit;
    if (!check_size(checker, instruction, k, operand)) {
        return;
    }
    const NasmMemory *memory = &operand->memory;
    int width = access_width(instruction, operand);
    bool is_write = access_writes_memory(instruction, k);
    const char *verb = is_write ? "escrita" : "leitura";
    const NasmStruc *struc;
    const NasmField *field;
    int64_t offset;
    bool has_field = has_register(memory)
                     && field_target(rules, unit, memory, &struc, &field, &offset);
    Str unchecked = unchecked_index(rules, unit, checker->statement, memory);
    if (unchecked.length > 0) {
        add(checker, "MEM011", unchecked, family_of(memory->index));
    }
    Str array;
    int64_t stride;
    Str scaled_register;
    if (mismatched_scaled_index(rules, unit, checker->statement, memory, &array, &stride,
                                &scaled_register)) {
        add(checker, "MEM010",
            str_format(arena, "acesso ao array %.*s usa %.*s, mas o indice escalado por %lld bytes "
                              "neste bloco esta em %.*s; provavel registrador de indice incorreto",
                       STR_PRINT(array), STR_PRINT(nasm_register_name(memory->index)),
                       (long long)stride, STR_PRINT(scaled_register)),
            array);
    }
    if (width == 0) {
        return;
    }
    if (has_field) {
        check_field(checker, struc, field, offset, width, verb, operand);
        return;
    }
    const NasmSymbol *symbol;
    if (indexed_array(rules, unit, checker->statement, memory, &symbol, &stride)) {
        if (symbol->unit > 1 && width > stride) {
            add(checker, "MEM006",
                str_format(arena, "acesso de %d bytes a elemento de %.*s com stride de %lld bytes; "
                                  "o acesso atravessa o elemento seguinte",
                           width, STR_PRINT(symbol->name), (long long)stride),
                symbol->name);
        }
        return;
    }
    if (symbol_target(rules, unit, memory, &symbol, &offset)) {
        check_symbol(checker, symbol, offset, width, is_write);
    }
}

static void check_instruction(Checker *checker, const NasmOperation *instruction) {
    Str m = instruction->word;
    if (str_equal(m, STR_LIT("div")) || str_equal(m, STR_LIT("idiv"))) {
        Str hit = unchecked_divisor(checker->rules, checker->unit, checker->statement,
                                    instruction);
        if (hit.length > 0) {
            add(checker, "DIV001",
                str_format(checker->rules->arena,
                           "o divisor de %.*s vem de %.*s, que pode ser zero, e nao e testado "
                           "antes: div por zero gera excecao (#DE); teste-o (test reg, reg / jz) "
                           "ou garanta que nunca e zero",
                           STR_PRINT(m), STR_PRINT(hit)),
                hit);
        }
    }
    if (str_equal(m, STR_LIT("lea")) || str_starts_with(m, STR_LIT("prefetch"))) {
        return;
    }
    for (size_t k = 0; k < instruction->operand_count; k++) {
        if (instruction->operands[k].kind == NASM_OPERAND_MEMORY) {
            check_operand(checker, instruction, k, &instruction->operands[k]);
        }
    }
}

FindingList memory_check(const Program *program) {
    MemoryRules rules = { .program = program, .arena = program->arena };
    find_written_symbols(&rules);
    FindingList findings;
    finding_list_init(&findings, program->arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                size_t i = *(size_t *)vec_at(order, k);
                const NasmOperation *instruction = program_instruction(program, u, i);
                if (instruction != nullptr) {
                    Checker checker = { &rules, u, i, &findings };
                    check_instruction(&checker, instruction);
                }
            }
        }
    }
    return findings;
}
