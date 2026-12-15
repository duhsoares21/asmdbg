/*
 * analysis/dos.c — the 16-bit walk of each routine and the DOS checks made on the way.
 *
 * The states of one walk live in an arena of their own, freed when the walk ends: a state
 * holds a symbolic stack of up to 64 words, and a walk may visit every instruction.
 */
#include "analysis/dos.h"

#include <string.h>

#include "analysis/mnemonics.h"

constexpr size_t STACK_WORDS = 64;
constexpr int WALK_BUDGET = 20'000;
constexpr size_t WALK_ARENA_BLOCK = 256 * 1024;

/* ------------------------------------------------------------------ values */

typedef enum : uint8_t {
    DOS_UNKNOWN,
    DOS_NUMBER,
    DOS_SYMBOL,                 /* the address (offset) of a symbol of the program */
    DOS_PROGRAM,                /* the program's segment (CS of a .COM) */
    DOS_PSP,                    /* the PSP's segment (DS and ES at the start of an .EXE) */
} DosValueKind;

typedef struct {
    DosValueKind kind;
    int64_t number;             /* NUMBER; SYMBOL: the offset from the symbol */
    Str name;                   /* SYMBOL */
} DosValue;

static const DosValue UNKNOWN = { 0 };

static DosValue number_value(int64_t number) {
    return (DosValue){ .kind = DOS_NUMBER, .number = number };
}

static bool same_value(DosValue a, DosValue b) {
    if (a.kind != b.kind) {
        return false;
    }
    if (a.kind == DOS_NUMBER) {
        return a.number == b.number;
    }
    if (a.kind == DOS_SYMBOL) {
        return a.number == b.number && str_equal(a.name, b.name);
    }
    return true;
}

static DosValue join_value(DosValue a, DosValue b) {
    return same_value(a, b) ? a : UNKNOWN;
}

/* ------------------------------------------------------------------ the state of AH */

typedef enum : uint8_t {
    AH_NUMBER,
    AH_SET,                     /* written with an unknown value (mov ah, bl; call): not reported */
    AH_PARAMETER,               /* came from the caller: not reported */
    AH_DESTROYED,               /* lost the intended function */
} AhKind;

typedef struct {
    AhKind kind;
    int64_t number;             /* NUMBER */
    bool has_site;              /* DESTROYED: false at the start of the program */
    size_t site;                /* DESTROYED: the statement that destroyed it */
    Str why;                    /* DESTROYED */
} Ah;

static bool same_ah(Ah a, Ah b) {
    if (a.kind != b.kind) {
        return false;
    }
    if (a.kind == AH_NUMBER) {
        return a.number == b.number;
    }
    if (a.kind == AH_DESTROYED) {
        return a.has_site == b.has_site && (!a.has_site || a.site == b.site)
               && str_equal(a.why, b.why);
    }
    return true;
}

static Ah join_ah(Ah a, Ah b) {
    if (same_ah(a, b) || a.kind == AH_DESTROYED) {
        return a;
    }
    if (b.kind == AH_DESTROYED) {
        return b;
    }
    if (a.kind == AH_PARAMETER || b.kind == AH_PARAMETER) {
        return (Ah){ .kind = AH_PARAMETER };
    }
    return (Ah){ .kind = AH_SET };
}

/* ------------------------------------------------------------------ the state */

/* The 16-bit general registers the walk follows, by family. */
typedef enum : uint8_t {
    GPR_AX,
    GPR_BX,
    GPR_CX,
    GPR_DX,
    GPR_SI,
    GPR_DI,
    GPR_BP,
    GPR_COUNT,
    GPR_NONE = GPR_COUNT,
} Gpr;

typedef enum : uint8_t {
    SEGMENT_DS,
    SEGMENT_ES,
    SEGMENT_SS,
    SEGMENT_COUNT,
} Segment;

typedef struct {
    bool has_depth;
    int64_t depth;              /* stack bytes since the routine's entry */
    Ah ah;
    DosValue regs[GPR_COUNT];
    DosValue segments[SEGMENT_COUNT];
    DosValue stack[STACK_WORDS];    /* the symbolic stack, top last */
    size_t stack_count;
    bool has_bp_depth;
    int64_t bp_depth;           /* the depth when BP was set from SP */
} DosState;

static bool same_state(const DosState *a, const DosState *b) {
    if (a->has_depth != b->has_depth || (a->has_depth && a->depth != b->depth)
        || a->has_bp_depth != b->has_bp_depth || (a->has_bp_depth && a->bp_depth != b->bp_depth)
        || !same_ah(a->ah, b->ah) || a->stack_count != b->stack_count) {
        return false;
    }
    for (int r = 0; r < GPR_COUNT; r++) {
        if (!same_value(a->regs[r], b->regs[r])) {
            return false;
        }
    }
    for (int s = 0; s < SEGMENT_COUNT; s++) {
        if (!same_value(a->segments[s], b->segments[s])) {
            return false;
        }
    }
    for (size_t k = 0; k < a->stack_count; k++) {
        if (!same_value(a->stack[k], b->stack[k])) {
            return false;
        }
    }
    return true;
}

/* Joins `b` into `a`. */
static void join_state(DosState *a, const DosState *b) {
    bool same_stack = a->stack_count == b->stack_count;
    for (size_t k = 0; same_stack && k < a->stack_count; k++) {
        a->stack[k] = join_value(a->stack[k], b->stack[k]);
    }
    if (!same_stack) {
        a->stack_count = 0;
    }
    if (!a->has_depth || !b->has_depth || a->depth != b->depth) {
        a->has_depth = false;
    }
    a->ah = join_ah(a->ah, b->ah);
    for (int r = 0; r < GPR_COUNT; r++) {
        a->regs[r] = join_value(a->regs[r], b->regs[r]);
    }
    for (int s = 0; s < SEGMENT_COUNT; s++) {
        a->segments[s] = join_value(a->segments[s], b->segments[s]);
    }
    if (!a->has_bp_depth || !b->has_bp_depth || a->bp_depth != b->bp_depth) {
        a->has_bp_depth = false;
    }
}

static Gpr gpr_of(const NasmRegister *reg) {
    static const char *const FAMILIES[GPR_COUNT] = {
        "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp",
    };
    if (reg->bank != NASM_BANK_GPR) {
        return GPR_NONE;
    }
    for (int r = 0; r < GPR_COUNT; r++) {
        if (strcmp(reg->family, FAMILIES[r]) == 0) {
            return (Gpr)r;
        }
    }
    return GPR_NONE;
}

static bool is_family(const NasmRegister *reg, const char *family) {
    return reg->bank == NASM_BANK_GPR && strcmp(reg->family, family) == 0;
}

static void forget_registers(DosState *state) {
    for (int r = 0; r < GPR_COUNT; r++) {
        state->regs[r] = UNKNOWN;
    }
}

static DosValue segment_value(const DosState *state, const char *name) {
    if (strcmp(name, "cs") == 0) {
        return (DosValue){ .kind = DOS_PROGRAM };
    }
    static const char *const NAMES[SEGMENT_COUNT] = { "ds", "es", "ss" };
    for (int s = 0; s < SEGMENT_COUNT; s++) {
        if (strcmp(name, NAMES[s]) == 0) {
            return state->segments[s];
        }
    }
    return UNKNOWN;
}

static void set_segment(DosState *state, const char *name, DosValue value) {
    static const char *const NAMES[SEGMENT_COUNT] = { "ds", "es", "ss" };
    for (int s = 0; s < SEGMENT_COUNT; s++) {
        if (strcmp(name, NAMES[s]) == 0) {
            state->segments[s] = value;
        }
    }
}

static void push_words(DosState *state, DosValue value, int bytes) {
    if (state->has_depth) {
        state->depth += bytes;
    }
    for (int w = 0; w < bytes / 2; w++) {
        if (state->stack_count == STACK_WORDS) {
            memmove(state->stack, state->stack + 1, (STACK_WORDS - 1) * sizeof(DosValue));
            state->stack_count -= 1;
        }
        state->stack[state->stack_count++] = bytes == 2 ? value : UNKNOWN;
    }
}

/* Pops `bytes`; the value of a single word, else unknown. */
static DosValue pop_words(DosState *state, int bytes) {
    if (state->has_depth) {
        state->depth -= bytes;
    }
    size_t words = (size_t)bytes / 2;
    DosValue top = state->stack_count > 0 ? state->stack[state->stack_count - 1] : UNKNOWN;
    state->stack_count = state->stack_count >= words ? state->stack_count - words : 0;
    return bytes == 2 ? top : UNKNOWN;
}

/* ------------------------------------------------------------------ the analysis */

typedef struct {
    const Program *program;
    Arena *arena;
    bool is_exe;
    size_t unit;
    FindingList *findings;
} Dos;

static void add(Dos *dos, const char *rule, size_t statement, Str message, size_t related,
                Str subject) {
    const Program *program = dos->program;
    Finding *finding = program_finding(program, rule, dos->unit, statement, message, nullptr);
    if (related != PROGRAM_NONE) {
        *(FindingLocation *)vec_push(&finding->related) = program_location(
            program, program_site(program, dos->unit, related));
    }
    finding->subject = subject;
    finding_list_add(dos->findings, finding);
}

static const NasmSymbolTable *unit_table(const Dos *dos) {
    return program_unit(dos->program, dos->unit)->table;
}

static const NasmSymbol *label_named(const Dos *dos, Str name) {
    const NasmSymbol *symbol = map_get(&unit_table(dos)->symbols, name);
    return symbol != nullptr && symbol->kind == NASM_SYMBOL_LABEL ? symbol : nullptr;
}

static bool raw_constant(const Dos *dos, const NasmNode *node, int64_t *value) {
    NasmExpr expr = { .root = node };
    return program_constant(dos->program, dos->unit, &expr, value);
}

static bool is_sign(const NasmNode *node, char sign) {
    return node->text.length == 1 && node->text.data[0] == sign;
}

/* The value of an immediate expression: a number, a symbol's address, or unknown. */
static DosValue expression_value(const Dos *dos, const NasmNode *node) {
    int64_t number;
    if (node->kind == NASM_NODE_SYMBOL) {
        if (raw_constant(dos, node, &number)) {
            return number_value(number & 0xFFFF);
        }
        if (label_named(dos, node->text) != nullptr) {
            return (DosValue){ .kind = DOS_SYMBOL, .name = node->text };
        }
        return UNKNOWN;
    }
    if (node->kind == NASM_NODE_BINARY && (is_sign(node, '+') || is_sign(node, '-'))) {
        bool is_plus = is_sign(node, '+');
        DosValue a = expression_value(dos, node->binary.left);
        DosValue b = expression_value(dos, node->binary.right);
        if (a.kind == DOS_SYMBOL && b.kind == DOS_NUMBER) {
            a.number += is_plus ? b.number : -b.number;
            return a;
        }
        if (b.kind == DOS_SYMBOL && a.kind == DOS_NUMBER && is_plus) {
            b.number += a.number;
            return b;
        }
    }
    return raw_constant(dos, node, &number) ? number_value(number & 0xFFFF) : UNKNOWN;
}

static DosValue operand_value(const Dos *dos, const DosState *state, const NasmOperand *operand) {
    if (operand->kind == NASM_OPERAND_IMMEDIATE) {
        return operand->expr.root != nullptr ? expression_value(dos, operand->expr.root) : UNKNOWN;
    }
    if (operand->kind != NASM_OPERAND_REGISTER) {
        return UNKNOWN;
    }
    const NasmRegister *reg = &operand->reg;
    if (reg->bank == NASM_BANK_SEGMENT) {
        return segment_value(state, reg->name);
    }
    Gpr gpr = gpr_of(reg);
    if (gpr == GPR_NONE) {
        return UNKNOWN;
    }
    if (reg->width == 16) {
        return state->regs[gpr];
    }
    if (reg->width == 8) {
        DosValue value = state->regs[gpr];
        if (value.kind == DOS_NUMBER) {
            return number_value(reg->is_high ? (value.number >> 8) & 0xFF : value.number & 0xFF);
        }
        if (gpr == GPR_AX && reg->is_high && state->ah.kind == AH_NUMBER) {
            return number_value(state->ah.number);
        }
    }
    return UNKNOWN;
}

/* Writes `value` to a register, keeping AH in step. */
static void write_register(DosState *state, const NasmRegister *reg, DosValue value) {
    if (reg->bank == NASM_BANK_SEGMENT) {
        bool is_segment = value.kind == DOS_PROGRAM || value.kind == DOS_PSP
                          || value.kind == DOS_NUMBER;
        set_segment(state, reg->name, is_segment ? value : UNKNOWN);
        return;
    }
    if (reg->bank != NASM_BANK_GPR) {
        return;
    }
    Gpr gpr = gpr_of(reg);
    if (reg->width == 8) {
        DosValue updated = UNKNOWN;
        if (gpr != GPR_NONE && state->regs[gpr].kind == DOS_NUMBER && value.kind == DOS_NUMBER) {
            int64_t old = state->regs[gpr].number;
            updated = number_value(reg->is_high ? (old & 0x00FF) | (value.number << 8)
                                                : (old & 0xFF00) | value.number);
        }
        if (gpr != GPR_NONE) {
            state->regs[gpr] = updated;
        }
        if (gpr == GPR_AX && reg->is_high) {
            state->ah = value.kind == DOS_NUMBER ? (Ah){ .kind = AH_NUMBER, .number = value.number }
                                                 : (Ah){ .kind = AH_SET };
        }
        return;
    }
    if (is_family(reg, "rsp")) {
        state->has_depth = false;
        return;
    }
    if (gpr != GPR_NONE) {
        state->regs[gpr] = reg->width == 16 ? value : UNKNOWN;
    }
    if (gpr == GPR_AX) {
        state->ah = value.kind == DOS_NUMBER
                        ? (Ah){ .kind = AH_NUMBER, .number = (value.number >> 8) & 0xFF }
                        : (Ah){ .kind = AH_SET };
    }
}

static void destroy_ax(DosState *state, size_t site, Str why) {
    state->regs[GPR_AX] = UNKNOWN;
    state->ah = (Ah){ .kind = AH_DESTROYED, .has_site = true, .site = site, .why = why };
}

static Str hex_text(Arena *arena, int64_t value, int digits) {
    return str_format(arena, "%0*llXh", digits, (unsigned long long)value);
}

static const char *segment_description(int64_t value) {
    switch (value) {
    case 0xB800:
        return "memoria de video de texto";
    case 0xB000:
        return "memoria de video monocromatica";
    case 0xA000:
        return "memoria de video VGA";
    case 0x0040:
        return "area de dados do BIOS";
    case 0x0000:
        return "tabela de vetores de interrupcao";
    default:
        return "outro segmento";
    }
}

static Str upper_copy(Arena *arena, const char *text) {
    size_t length = strlen(text);
    char *out = arena_alloc(arena, length + 1);
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        out[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    return (Str){ out, length };
}

static Str psp_message(Arena *arena, const char *segment, Str what) {
    return str_format(arena, "%.*s com %.*s ainda apontando para o PSP: o .EXE comeca com DS = ES "
                             "= PSP, nao com o segmento dos dados; carregue-o antes (mov ax, "
                             "seg_dos_dados / mov %s, ax)",
                      STR_PRINT(what), STR_PRINT(upper_copy(arena, segment)), segment);
}

/* ------------------------------------------------------------------ DOS005, DOS001 */

static void check_memory(Dos *dos, size_t statement, const NasmOperation *instruction,
                         const DosState *state) {
    Arena *arena = dos->arena;
    if (str_equal(instruction->word, STR_LIT("lea"))) {
        return;
    }
    for (size_t k = 0; k < instruction->operand_count; k++) {
        const NasmOperand *operand = &instruction->operands[k];
        if (operand->kind != NASM_OPERAND_MEMORY || operand->memory.displacement == nullptr
            || operand->memory.displacement->root == nullptr) {
            continue;
        }
        const NasmMemory *memory = &operand->memory;
        Vec symbols = nasm_node_symbols(arena, memory->displacement->root);
        Str name = { 0 };
        for (size_t n = 0; n < symbols.count && name.length == 0; n++) {
            Str candidate = *(Str *)vec_at(&symbols, n);
            if (label_named(dos, candidate) != nullptr) {
                name = candidate;
            }
        }
        if (name.length == 0) {
            continue;
        }
        const char *segment = memory->segment != nullptr ? memory->segment->name
                              : memory->base != nullptr && is_family(memory->base, "rbp") ? "ss"
                                                                                          : "ds";
        DosValue value = segment_value(state, segment);
        if (value.kind == DOS_PSP) {
            Str what = str_format(arena, "[%.*s] e acessado", STR_PRINT(name));
            add(dos, "DOS005", statement, psp_message(arena, segment, what), PROGRAM_NONE, name);
        } else if (value.kind == DOS_NUMBER) {
            Str upper = upper_copy(arena, segment);
            Str where = hex_text(arena, value.number, 4);
            add(dos, "DOS005", statement,
                str_format(arena, "[%.*s] usa %.*s = %.*s (%s), nao o segmento do programa: o "
                                  "acesso vai para %.*s:%.*s e nao para a variavel (restaure "
                                  "%.*s ou use cs:)",
                           STR_PRINT(name), STR_PRINT(upper), STR_PRINT(where),
                           segment_description(value.number), STR_PRINT(where), STR_PRINT(name),
                           STR_PRINT(upper)),
                PROGRAM_NONE, name);
        }
    }
}

/* The bytes of a label's data, up to the next label or instruction; false when they cannot
   be computed. */
static bool symbol_bytes(const Dos *dos, size_t label, StrBuilder *bytes) {
    const NasmSymbolTable *table = unit_table(dos);
    const Vec *placement = &table->placement;
    Str section = label < placement->count
                      ? ((NasmPlacement *)vec_at(placement, label))->section
                      : (Str){ 0 };
    for (size_t j = label; j < table->statements.count; j++) {
        const NasmStatement *statement = vec_at(&table->statements, j);
        if (j > label && statement->label != nullptr) {
            break;
        }
        if (j < placement->count
            && !str_equal(((NasmPlacement *)vec_at(placement, j))->section, section)) {
            continue;
        }
        const NasmOperation *op = &statement->op;
        if (op->kind == NASM_OP_INSTRUCTION) {
            break;
        }
        if (op->kind == NASM_OP_RESERVE) {
            return str_builder_result(bytes).length > 0;
        }
        if (op->kind != NASM_OP_DATA) {
            continue;
        }
        if (op->times != nullptr) {
            return false;
        }
        for (size_t i = 0; i < op->item_count; i++) {
            const NasmDataItem *item = &op->items[i];
            if (item->kind == NASM_ITEM_STRING) {
                str_builder_append(bytes, item->bytes);
                size_t unit = (size_t)op->unit;
                for (size_t pad = item->bytes.length; unit > 1 && pad % unit != 0; pad++) {
                    str_builder_append_char(bytes, '\0');
                }
                continue;
            }
            if (item->kind != NASM_ITEM_EXPR || item->expr.root == nullptr) {
                return false;
            }
            DosValue value = expression_value(dos, item->expr.root);
            int64_t number = value.number;
            if (value.kind != DOS_NUMBER && !raw_constant(dos, item->expr.root, &number)) {
                return false;
            }
            for (int b = 0; b < op->unit; b++) {
                uint8_t byte = b < 8 ? (uint8_t)((uint64_t)number >> (8 * b))
                                     : (number < 0 ? 0xFF : 0x00);
                str_builder_append_char(bytes, (char)byte);
            }
        }
    }
    return true;
}

static void check_dollar(Dos *dos, size_t statement, const DosState *state) {
    Arena *arena = dos->arena;
    DosValue ds = state->segments[SEGMENT_DS];
    if (ds.kind == DOS_PSP) {
        add(dos, "DOS005", statement,
            psp_message(arena, "ds", STR_LIT("int 21h/09h le a string em DS:DX")), PROGRAM_NONE,
            STR_LIT("ds"));
        return;
    }
    if (ds.kind == DOS_NUMBER) {
        add(dos, "DOS005", statement,
            str_format(arena, "int 21h/09h le a string em DS:DX com DS = %.*s (%s), nao o segmento "
                              "do programa: restaure DS (push cs / pop ds) antes",
                       STR_PRINT(hex_text(arena, ds.number, 4)), segment_description(ds.number)),
            PROGRAM_NONE, STR_LIT("ds"));
        return;
    }
    DosValue dx = state->regs[GPR_DX];
    if (dx.kind != DOS_SYMBOL) {
        return;
    }
    const NasmSymbol *symbol = label_named(dos, dx.name);
    if (symbol == nullptr) {
        return;
    }
    StrBuilder builder;
    str_builder_init(&builder, arena);
    if (!symbol_bytes(dos, symbol->statement, &builder)) {
        return;
    }
    Str data = str_builder_result(&builder);
    size_t from = dx.number > 0 ? (size_t)dx.number : 0;
    Str rest = from < data.length ? str_slice(data, from, data.length) : (Str){ 0 };
    if (rest.length == 0 || memchr(rest.data, '$', rest.length) == nullptr) {
        add(dos, "DOS001", statement,
            str_format(arena, "int 21h/09h imprime ate o primeiro '$', mas %.*s nao tem '$': o DOS "
                              "continua imprimindo o que vier depois na memoria (termine a string "
                              "com \"$\")",
                       STR_PRINT(dx.name)),
            symbol->statement, dx.name);
    }
}

/* ------------------------------------------------------------------ interrupts */

static void exe_exit(Dos *dos, size_t statement, Str what) {
    add(dos, "DOS004", statement,
        str_format(dos->arena, "%.*s so encerra o programa com CS = PSP (caso do .COM): num .EXE o "
                               "CS e o segmento de codigo e o DOS nao acha o PSP; termine com mov "
                               "ax, 4C00h / int 21h",
                   STR_PRINT(what)),
        PROGRAM_NONE, (Str){ 0 });
}

static bool is_listed(int64_t value, const int *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (list[i] == value) {
            return true;
        }
    }
    return false;
}

/* INT 21h functions that return their result (or error code) in the whole of AX. */
static const int AX_RETURN_21[] = {
    0x30, 0x36, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4D, 0x4E, 0x4F, 0x56, 0x57, 0x59, 0x5A, 0x5B, 0x5C,
};

/* Functions that change only AL (or nothing). */
static const int KEEP_REGISTERS_21[] = {
    0x01, 0x02, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0E, 0x19, 0x25, 0x3C, 0x3D,
    0x3E, 0x3F, 0x40, 0x41,
};

static bool interrupt_21(Dos *dos, size_t statement, DosState *state) {
    Arena *arena = dos->arena;
    Ah ah = state->ah;
    if (ah.kind == AH_DESTROYED) {
        Str message = ah.has_site
                          ? str_format(arena, "int 21h sem a funcao em AH: %.*s e AH nao foi "
                                              "carregado de novo (mov ah, NNh antes do int 21h)",
                                       STR_PRINT(ah.why))
                          : STR_LIT("int 21h sem a funcao em AH: nenhum caminho desde o inicio do "
                                    "programa carrega AH (mov ah, NNh antes do int 21h)");
        add(dos, "DOS002", statement, message, ah.has_site ? ah.site : PROGRAM_NONE,
            STR_LIT("ah"));
        ah = (Ah){ .kind = AH_SET };
    }
    if (ah.kind != AH_NUMBER) {
        forget_registers(state);
        state->ah = (Ah){ .kind = ah.kind == AH_PARAMETER ? AH_PARAMETER : AH_SET };
        set_segment(state, "es", UNKNOWN);
        return false;
    }
    int64_t function = ah.number;
    if (function == 0x00 || function == 0x31 || function == 0x4C) {
        if (dos->is_exe && function == 0x00) {
            exe_exit(dos, statement, STR_LIT("int 21h/00h"));
        }
        return true;
    }
    if (function == 0x09) {
        check_dollar(dos, statement, state);
    }
    if (is_listed(function, AX_RETURN_21, sizeof AX_RETURN_21 / sizeof AX_RETURN_21[0])) {
        destroy_ax(state, statement,
                   str_format(arena, "o int 21h com AH=%.*s devolve o resultado em AX",
                              STR_PRINT(hex_text(arena, function, 2))));
    } else {
        state->regs[GPR_AX] = UNKNOWN;
        state->ah = ah;
    }
    if (!is_listed(function, KEEP_REGISTERS_21,
                   sizeof KEEP_REGISTERS_21 / sizeof KEEP_REGISTERS_21[0])) {
        state->regs[GPR_BX] = UNKNOWN;
        state->regs[GPR_CX] = UNKNOWN;
        state->regs[GPR_DX] = UNKNOWN;
    }
    if (function == 0x35) {
        set_segment(state, "es", UNKNOWN);
    }
    return false;
}

/* The effect of an interrupt; true when it ends the program. */
static bool interrupt(Dos *dos, size_t statement, DosValue number, DosState *state) {
    Arena *arena = dos->arena;
    bool is_known = number.kind == DOS_NUMBER;
    int64_t n = number.number;
    if (is_known && (n == 0x20 || n == 0x27)) {
        if (dos->is_exe) {
            exe_exit(dos, statement, str_format(arena, "int %02llXh", (unsigned long long)n));
        }
        return true;
    }
    Ah ah = state->ah;
    if (is_known && n == 0x21) {
        return interrupt_21(dos, statement, state);
    }
    if (is_known && n == 0x16) {
        bool reads_key = ah.kind == AH_NUMBER
                         && (ah.number == 0x00 || ah.number == 0x01 || ah.number == 0x10
                             || ah.number == 0x11);
        if (reads_key) {
            destroy_ax(state, statement,
                       STR_LIT("o int 16h devolve a tecla em AX (AH = scancode)"));
        } else {
            state->regs[GPR_AX] = UNKNOWN;
            if (ah.kind != AH_NUMBER && ah.kind != AH_DESTROYED) {
                state->ah = (Ah){ .kind = AH_SET };
            }
        }
        return false;
    }
    if (is_known && n == 0x10) {
        if (ah.kind == AH_NUMBER && (ah.number == 0x08 || ah.number == 0x0F)) {
            destroy_ax(state, statement,
                       str_format(arena, "o int 10h com AH=%.*s devolve o resultado em AX",
                                  STR_PRINT(hex_text(arena, ah.number, 2))));
        }
        return false;
    }
    if (is_known && n == 0x33) {
        destroy_ax(state, statement, STR_LIT("o int 33h devolve o resultado em AX"));
        return false;
    }
    forget_registers(state);
    state->ah = (Ah){ .kind = AH_SET };
    return false;
}

/* ------------------------------------------------------------------ one instruction */

static bool is_mnemonic(Str m, const char *word) {
    return str_equal(m, str_from_cstr(word));
}

static bool add_or_sub_sp(Dos *dos, const NasmOperation *instruction, DosState *state) {
    const NasmOperand *operands = instruction->operands;
    Str m = instruction->word;
    if ((is_mnemonic(m, "add") || is_mnemonic(m, "sub")) && instruction->operand_count == 2) {
        DosValue k = operand_value(dos, state, &operands[1]);
        if (k.kind == DOS_NUMBER && state->has_depth) {
            int64_t amount = (k.number & 0x8000) != 0 ? k.number - 0x10000 : k.number;
            state->depth += is_mnemonic(m, "sub") ? amount : -amount;
            return false;
        }
    }
    state->has_depth = false;
    return false;
}

static void step_arithmetic(Dos *dos, const NasmOperation *instruction, DosState *state) {
    const NasmOperand *operands = instruction->operands;
    const NasmRegister *reg = &operands[0].reg;
    Str m = instruction->word;
    DosValue current = operand_value(dos, state, &operands[0]);
    bool has_delta = false;
    int64_t delta = 0;
    if (is_mnemonic(m, "inc") || is_mnemonic(m, "dec")) {
        has_delta = true;
        delta = is_mnemonic(m, "inc") ? 1 : -1;
    } else if (instruction->operand_count == 2) {
        DosValue k = operand_value(dos, state, &operands[1]);
        if (k.kind == DOS_NUMBER) {
            has_delta = true;
            delta = is_mnemonic(m, "add") ? k.number : -k.number;
        }
    }
    DosValue value = UNKNOWN;
    if (current.kind == DOS_NUMBER && has_delta) {
        value = number_value((current.number + delta) & (reg->width == 8 ? 0xFF : 0xFFFF));
    } else if (current.kind == DOS_SYMBOL && has_delta && reg->width == 16) {
        value = current;
        value.number += delta;
    }
    write_register(state, reg, value);
}

/* The effect of an instruction on the state; true when it ends the path. */
static bool step(Dos *dos, size_t statement, const NasmOperation *instruction, DosState *state) {
    static const char *const CLOBBER_AX[] = {
        "mul", "div", "idiv", "cbw", "aad", "aam", "lodsw", "lahf", nullptr,
    };
    static const char *const NO_WRITE[] = {
        "cmp", "test", "push", "pushf", "pushfd", "out", "outsb", "outsw", "cld", "std", "cli",
        "sti", "clc", "stc", "cmc", "nop", "jmp", "call", "int", "into", "int3", "bt", "wait",
        "fwait", "hlt", "stosb", "stosw", "movsb", "movsw", "cmpsb", "cmpsw", "scasb", "scasw",
        "bound", "enter", "leave", "pusha", nullptr,
    };
    static const char *const STRING_OPERATIONS[] = {
        "movs", "movsb", "movsw", "movsd", "stos", "stosb", "stosw", "stosd", "cmps", "cmpsb",
        "cmpsw", "cmpsd", "scas", "scasb", "scasw", "scasd", "lods", "lodsd", "insb", "insw",
        "outsb", "outsw", nullptr,
    };
    static const char *const LOOPS[] = { "loop", "loope", "loopne", "loopz", "loopnz", nullptr };
    Arena *arena = dos->arena;
    Str m = instruction->word;
    size_t count = instruction->operand_count;
    const NasmOperand *operands = instruction->operands;
    bool first_is_register = count > 0 && operands[0].kind == NASM_OPERAND_REGISTER;
    check_memory(dos, statement, instruction, state);

    if (is_mnemonic(m, "int") && count > 0) {
        return interrupt(dos, statement, operand_value(dos, state, &operands[0]), state);
    }
    if (is_mnemonic(m, "int3") || is_mnemonic(m, "into")) {
        return false;
    }
    if (is_mnemonic(m, "mov") && count == 2 && first_is_register) {
        const NasmRegister *destination = &operands[0].reg;
        const NasmOperand *source = &operands[1];
        bool source_is_register = source->kind == NASM_OPERAND_REGISTER;
        if (is_family(destination, "rsp")) {
            if (source_is_register && strcmp(source->reg.family, "rbp") == 0) {
                state->has_depth = state->has_bp_depth;
                state->depth = state->bp_depth;
            } else {
                state->has_depth = false;
            }
            return false;
        }
        if (strcmp(destination->family, "rbp") == 0 && destination->width == 16
            && source_is_register && strcmp(source->reg.family, "rsp") == 0) {
            state->has_bp_depth = state->has_depth;
            state->bp_depth = state->depth;
        }
        DosValue value = source->kind == NASM_OPERAND_MEMORY ? UNKNOWN
                                                             : operand_value(dos, state, source);
        write_register(state, destination, value);
        return false;
    }
    if (is_mnemonic(m, "lea") && count == 2 && first_is_register
        && operands[1].kind == NASM_OPERAND_MEMORY) {
        const NasmMemory *memory = &operands[1].memory;
        DosValue value = UNKNOWN;
        if (memory->base == nullptr && memory->index == nullptr && memory->displacement != nullptr
            && memory->displacement->root != nullptr) {
            value = expression_value(dos, memory->displacement->root);
        }
        write_register(state, &operands[0].reg, value);
        return false;
    }
    if ((is_mnemonic(m, "xor") || is_mnemonic(m, "sub")) && count == 2 && first_is_register
        && operands[1].kind == NASM_OPERAND_REGISTER
        && strcmp(operands[0].reg.name, operands[1].reg.name) == 0) {
        write_register(state, &operands[0].reg, number_value(0));
        return false;
    }
    bool is_arithmetic = is_mnemonic(m, "inc") || is_mnemonic(m, "dec") || is_mnemonic(m, "add")
                         || is_mnemonic(m, "sub");
    if (is_arithmetic && first_is_register) {
        const NasmRegister *reg = &operands[0].reg;
        if (is_family(reg, "rsp") && reg->width == 16) {
            return add_or_sub_sp(dos, instruction, state);
        }
        step_arithmetic(dos, instruction, state);
        return false;
    }
    if (is_mnemonic(m, "push")) {
        if (first_is_register && operands[0].reg.width == 32) {
            push_words(state, UNKNOWN, 4);
        } else {
            push_words(state, count > 0 ? operand_value(dos, state, &operands[0]) : UNKNOWN, 2);
        }
        return false;
    }
    if (is_mnemonic(m, "pop")) {
        DosValue value = pop_words(state, 2);
        if (first_is_register) {
            write_register(state, &operands[0].reg, value);
        }
        return false;
    }
    if (is_mnemonic(m, "pushf") || is_mnemonic(m, "pushfw")) {
        push_words(state, UNKNOWN, 2);
        return false;
    }
    if (is_mnemonic(m, "popf") || is_mnemonic(m, "popfw")) {
        pop_words(state, 2);
        return false;
    }
    if (is_mnemonic(m, "pushfd")) {
        push_words(state, UNKNOWN, 4);
        return false;
    }
    if (is_mnemonic(m, "popfd")) {
        pop_words(state, 4);
        return false;
    }
    if (is_mnemonic(m, "pusha") || is_mnemonic(m, "pushaw") || is_mnemonic(m, "pushad")) {
        push_words(state, UNKNOWN, is_mnemonic(m, "pushad") ? 32 : 16);
        return false;
    }
    if (is_mnemonic(m, "popa") || is_mnemonic(m, "popaw") || is_mnemonic(m, "popad")) {
        pop_words(state, is_mnemonic(m, "popad") ? 32 : 16);
        forget_registers(state);
        state->ah = (Ah){ .kind = AH_SET };
        return false;
    }
    if (is_mnemonic(m, "enter")) {
        DosValue size = count > 0 ? operand_value(dos, state, &operands[0]) : UNKNOWN;
        push_words(state, state->regs[GPR_BP], 2);
        state->has_bp_depth = state->has_depth;
        state->bp_depth = state->depth;
        if (size.kind == DOS_NUMBER && state->has_depth) {
            state->depth += size.number;
        } else {
            state->has_depth = false;
        }
        state->regs[GPR_BP] = UNKNOWN;
        return false;
    }
    if (is_mnemonic(m, "leave")) {
        state->has_depth = state->has_bp_depth;
        state->depth = state->bp_depth - 2;
        if (state->stack_count > 0) {
            state->stack_count -= 1;
        }
        state->regs[GPR_BP] = UNKNOWN;
        return false;
    }
    if (is_mnemonic(m, "call")) {
        forget_registers(state);
        state->ah = (Ah){ .kind = AH_SET };
        return false;
    }
    if ((is_mnemonic(m, "lds") || is_mnemonic(m, "les")) && first_is_register) {
        write_register(state, &operands[0].reg, UNKNOWN);
        set_segment(state, is_mnemonic(m, "lds") ? "ds" : "es", UNKNOWN);
        return false;
    }
    if (is_mnemonic(m, "xchg") && count == 2) {
        bool reads_a = operands[0].kind != NASM_OPERAND_MEMORY;
        bool reads_b = operands[1].kind != NASM_OPERAND_MEMORY;
        DosValue a = reads_a ? operand_value(dos, state, &operands[0]) : UNKNOWN;
        DosValue b = reads_b ? operand_value(dos, state, &operands[1]) : UNKNOWN;
        if (first_is_register) {
            write_register(state, &operands[0].reg, b);
        }
        if (operands[1].kind == NASM_OPERAND_REGISTER) {
            write_register(state, &operands[1].reg, a);
        }
        return false;
    }
    if (mnemonic_in(m, CLOBBER_AX) || (is_mnemonic(m, "imul") && count == 1)) {
        bool is_multiply = is_mnemonic(m, "mul") || is_mnemonic(m, "imul")
                           || is_mnemonic(m, "div") || is_mnemonic(m, "idiv");
        if (is_multiply && count > 0 && operands[0].kind != NASM_OPERAND_IMMEDIATE) {
            int width = first_is_register ? operands[0].reg.width
                                          : (operands[0].size != 0 ? operands[0].size : 1) * 8;
            if (width >= 16) {
                state->regs[GPR_DX] = UNKNOWN;
            }
        }
        if (is_mnemonic(m, "lahf")) {
            state->regs[GPR_AX] = UNKNOWN;
            state->ah = (Ah){ .kind = AH_SET };
            return false;
        }
        destroy_ax(state, statement,
                   str_format(arena, "'%.*s' grava o resultado em AX", STR_PRINT(m)));
        return false;
    }
    if (is_mnemonic(m, "in") && first_is_register) {
        if (operands[0].reg.width >= 16) {
            destroy_ax(state, statement, STR_LIT("'in ax' grava a porta em AX"));
        } else {
            write_register(state, &operands[0].reg, UNKNOWN);
        }
        return false;
    }
    if (is_mnemonic(m, "lodsb") || is_mnemonic(m, "xlat") || is_mnemonic(m, "xlatb")) {
        state->regs[GPR_AX] = UNKNOWN;  /* writes AL */
        return false;
    }
    if (is_mnemonic(m, "cwd")) {
        state->regs[GPR_DX] = UNKNOWN;
        return false;
    }
    if (mnemonic_in(m, LOOPS)) {
        state->regs[GPR_CX] = UNKNOWN;
        return false;
    }
    if (is_mnemonic(m, "rep") || is_mnemonic(m, "repe") || is_mnemonic(m, "repne")
        || instruction->prefix_count > 0) {
        state->regs[GPR_CX] = UNKNOWN;
    }
    if (mnemonic_in(m, STRING_OPERATIONS)) {
        state->regs[GPR_SI] = UNKNOWN;
        state->regs[GPR_DI] = UNKNOWN;
        return false;
    }
    if (mnemonic_in(m, NO_WRITE) || mnemonic_is_conditional_jump(m) || mnemonic_is_return(m)) {
        return false;
    }
    /* Other instructions: the first operand, a register, gets an unknown value. */
    if (first_is_register) {
        write_register(state, &operands[0].reg, UNKNOWN);
    }
    return false;
}

/* ------------------------------------------------------------------ the walk */

static Str function_name_at(const Dos *dos, size_t statement) {
    const Program *program = dos->program;
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->unit == dos->unit && function->entry == statement) {
            return function->name;
        }
    }
    return STR_LIT("a rotina seguinte");
}

/* DOS006 for a jmp, call or jcc whose target is a data label. */
static bool jumps_into_data(Dos *dos, size_t statement, const NasmOperation *instruction) {
    Str name = program_branch_symbol(instruction);
    if (name.length == 0) {
        return false;
    }
    const NasmSymbol *symbol = label_named(dos, name);
    bool is_data = symbol != nullptr && symbol->section.length > 0
                   && !str_equal(symbol->section, NASM_ABSOLUTE_SECTION) && symbol->unit != 0;
    if (!is_data
        || program_first_instruction_from(dos->program, dos->unit, symbol->statement)
               != PROGRAM_NONE) {
        return false;
    }
    add(dos, "DOS006", statement,
        str_format(dos->arena, "'%.*s %.*s' desvia para dados: o processador executa os bytes de "
                               "%.*s como instrucoes",
                   STR_PRINT(instruction->word), STR_PRINT(name), STR_PRINT(name)),
        symbol->statement, name);
    return true;
}

static void fell_off(Dos *dos, size_t statement, const NasmOperation *instruction,
                     bool is_entry) {
    const ProgramUnit *view = program_unit(dos->program, dos->unit);
    ProgramPlace place = view->places[statement];
    const Vec *order = &((ProgramSection *)vec_at(&view->sections, place.section))->statements;
    const char *into = place.position + 1 < order->count
                           ? "nos dados que vem a seguir"
                           : "no fim do codigo (o que vier depois na memoria)";
    if (is_entry) {
        add(dos, "DOS004", statement,
            str_format(dos->arena, "o programa chega ao fim sem encerrar: depois de '%.*s' a "
                                   "execucao continua %s; termine com mov ax, 4C00h / int 21h (ou "
                                   "int 20h)",
                       STR_PRINT(instruction->word), into),
            PROGRAM_NONE, (Str){ 0 });
    } else {
        add(dos, "DOS006", statement,
            str_format(dos->arena, "depois de '%.*s' a execucao continua %s: falta ret ou jmp",
                       STR_PRINT(instruction->word), into),
            PROGRAM_NONE, (Str){ 0 });
    }
}

typedef struct {
    size_t start;
    bool is_entry;
    const bool *called;         /* [statement]: entries of called or global functions */
    const bool *stops;          /* [statement]: where the walk does not go (or nullptr) */
    bool *seen;                 /* [statement]: filled with what the walk reached */
} Walk;

static void report_return(Dos *dos, size_t statement, Str m, const DosState *after,
                          bool is_entry) {
    if (is_entry && dos->is_exe && is_mnemonic(m, "ret") && after->has_depth
        && after->depth == 0) {
        add(dos, "DOS004", statement,
            STR_LIT("'ret' no programa principal do .EXE: o DOS nao deixa endereco de retorno na "
                    "pilha (no .COM ha um 0000 que leva ao INT 20h); termine com mov ax, 4C00h / "
                    "int 21h"),
            PROGRAM_NONE, (Str){ 0 });
        return;
    }
    if (after->has_depth && after->depth != 0) {
        int64_t depth = after->depth;
        Str what = depth > 0
                       ? str_format(dos->arena, "%lld bytes a mais na pilha (push sem pop)",
                                    (long long)depth)
                       : str_format(dos->arena, "%lld bytes a menos na pilha (pop sem push)",
                                    (long long)-depth);
        add(dos, "DOS003", statement,
            str_format(dos->arena, "'%.*s' com %.*s: o %.*s usa como endereco de retorno uma word "
                                   "que nao e o retorno",
                       STR_PRINT(m), STR_PRINT(what), STR_PRINT(m)),
            PROGRAM_NONE, (Str){ 0 });
    }
}

static void walk(Dos *dos, const Walk *plan) {
    const Program *program = dos->program;
    size_t unit = dos->unit;
    size_t count = unit_table(dos)->statements.count;
    Arena scratch;
    arena_init(&scratch, WALK_ARENA_BLOCK);
    DosState **states = arena_alloc(&scratch, count * sizeof(DosState *) + 1);
    bool *reported_join = arena_alloc(&scratch, count + 1);
    DosState *start = arena_alloc(&scratch, sizeof(DosState));
    *start = (DosState){ .has_depth = true };
    if (plan->is_entry) {
        start->ah = (Ah){ .kind = AH_DESTROYED, .why = STR_LIT("inicio do programa") };
        DosValue segment = { .kind = dos->is_exe ? DOS_PSP : DOS_PROGRAM };
        start->segments[SEGMENT_DS] = segment;
        start->segments[SEGMENT_ES] = segment;
        start->segments[SEGMENT_SS] = dos->is_exe ? UNKNOWN : segment;
    } else {
        start->ah = (Ah){ .kind = AH_PARAMETER };
    }
    states[plan->start] = start;
    Vec work;                   /* size_t, last in, first out */
    vec_init(&work, &scratch, sizeof(size_t));
    *(size_t *)vec_push(&work) = plan->start;
    DosState after;
    for (int budget = WALK_BUDGET; work.count > 0 && budget > 0; budget--) {
        size_t i = *(size_t *)vec_at(&work, work.count - 1);
        work.count -= 1;
        plan->seen[i] = true;
        const NasmOperation *instruction = program_instruction(program, unit, i);
        if (instruction == nullptr) {
            continue;
        }
        Str m = instruction->word;
        after = *states[i];
        bool ends = step(dos, i, instruction, &after);
        if (mnemonic_is_return(m)) {
            report_return(dos, i, m, &after, plan->is_entry);
            continue;
        }
        if (ends || mnemonic_is_stop(m)) {
            continue;
        }
        size_t successors[2];
        int successor_count = 0;
        size_t fall = PROGRAM_NONE;
        bool is_jump = is_mnemonic(m, "jmp");
        if (is_jump || mnemonic_is_conditional_jump(m)) {
            Target target = program_target(program, unit, instruction);
            if (jumps_into_data(dos, i, instruction)) {
                /* reported; the path does not go on through the target */
            } else if (target.unit == unit && target.statement != PROGRAM_NONE) {
                bool is_other_routine = target.kind == TARGET_FUNCTION
                                        && target.function != nullptr
                                        && target.statement != plan->start
                                        && (target.function->reasons & FUNCTION_CALLED) != 0;
                if (!is_other_routine) {
                    successors[successor_count++] = target.statement;
                }
            }
            if (!is_jump) {
                fall = program_next_instruction(program, unit, i);
            }
        } else {
            if (is_mnemonic(m, "call")) {
                jumps_into_data(dos, i, instruction);
            }
            fall = program_next_instruction(program, unit, i);
        }
        if (!is_jump) {
            if (fall == PROGRAM_NONE) {
                fell_off(dos, i, instruction, plan->is_entry);
            } else if (plan->called[fall] && fall != plan->start) {
                if (plan->is_entry) {
                    Str name = function_name_at(dos, fall);
                    add(dos, "DOS004", i,
                        str_format(dos->arena, "o programa nao encerra antes de %.*s: falta mov "
                                               "ax, 4C00h / int 21h (ou int 20h); a execucao cai "
                                               "em %.*s",
                                   STR_PRINT(name), STR_PRINT(name)),
                        PROGRAM_NONE, name);
                }
            } else {
                successors[successor_count++] = fall;
            }
        }
        for (int s = 0; s < successor_count; s++) {
            size_t next = successors[s];
            if (plan->stops != nullptr && plan->stops[next] && next != plan->start) {
                continue;
            }
            DosState *old = states[next];
            if (old == nullptr) {
                states[next] = arena_alloc(&scratch, sizeof(DosState));
                *states[next] = after;
                *(size_t *)vec_push(&work) = next;
                continue;
            }
            if (old->has_depth && after.has_depth && old->depth != after.depth
                && !reported_join[next]) {
                reported_join[next] = true;
                add(dos, "DOS003", next,
                    str_format(dos->arena, "a pilha chega aqui com profundidades diferentes (%lld "
                                           "e %lld bytes): algum caminho tem push sem pop (ou pop "
                                           "sem push)",
                               (long long)old->depth, (long long)after.depth),
                    i, (Str){ 0 });
            }
            DosState joined = *old;
            join_state(&joined, &after);
            if (!same_state(&joined, old)) {
                *old = joined;
                *(size_t *)vec_push(&work) = next;
            }
        }
    }
    arena_free(&scratch);
}

/* The first instruction of the image: in .text (or the first code section), unless data
   comes first. */
static size_t first_instruction(const Dos *dos) {
    const ProgramUnit *view = program_unit(dos->program, dos->unit);
    if (view->sections.count == 0) {
        return PROGRAM_NONE;
    }
    const ProgramSection *section = vec_at(&view->sections, 0);
    for (size_t s = 0; s < view->sections.count; s++) {
        const ProgramSection *candidate = vec_at(&view->sections, s);
        if (str_equal(candidate->name, STR_LIT(".text"))) {
            section = candidate;
        }
    }
    for (size_t k = 0; k < section->statements.count; k++) {
        size_t i = *(size_t *)vec_at(&section->statements, k);
        NasmOpKind kind = ((NasmStatement *)vec_at(&view->table->statements, i))->op.kind;
        if (kind == NASM_OP_INSTRUCTION) {
            return i;
        }
        if (kind == NASM_OP_DATA || kind == NASM_OP_RESERVE) {
            return PROGRAM_NONE;
        }
    }
    return PROGRAM_NONE;
}

FindingList dos_check(const Program *program, bool is_exe) {
    Arena *arena = program->arena;
    FindingList findings;
    finding_list_init(&findings, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        Dos dos = { program, arena, is_exe, u, &findings };
        size_t count = unit_table(&dos)->statements.count;
        bool *called = arena_alloc(arena, count + 1);
        bool *is_entry = arena_alloc(arena, count + 1);
        bool *done = arena_alloc(arena, count + 1);
        for (size_t f = 0; f < program->functions.count; f++) {
            const Function *function = *(Function **)vec_at(&program->functions, f);
            if (function->unit != u || function->entry == PROGRAM_NONE) {
                continue;
            }
            is_entry[function->entry] = true;
            if ((function->reasons & (FUNCTION_CALLED | FUNCTION_GLOBAL)) != 0) {
                called[function->entry] = true;
            }
        }
        size_t first = PROGRAM_NONE;
        if (is_exe) {
            const NasmSymbol *start = label_named(&dos, STR_LIT("..start"));
            if (start != nullptr) {
                first = program_first_instruction_from(program, u, start->statement);
            }
        } else if (u == 0) {
            first = first_instruction(&dos);
        }
        if (first != PROGRAM_NONE) {
            walk(&dos, &(Walk){ first, true, called, nullptr, done });
        }
        for (size_t e = 0; e < count; e++) {
            if (is_entry[e] && !done[e]) {
                walk(&dos, &(Walk){ e, false, called, called, done });
            }
        }
    }
    return findings;
}
