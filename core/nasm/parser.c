/*
 * nasm/parser.c — reading preprocessed lines into statements. See parser.h.
 *
 * A line is read from the left: a bracketed directive; or a first word that is a keyword
 * (the line is an operation); or a label, with or without ':', then maybe an operation.
 * Reading an operation picks its kind by the first word after an optional `times N`.
 * Any failure on the way turns the operation into "unknown" with the reason, but a label
 * already read stays, so the symbol table still sees it.
 */
#include "nasm/parser.h"

#include <string.h>

#include "nasm/text.h"

/* ------------------------------------------------------------------ text helpers */

/* Splits at the first space (only ' ', as Python's str.partition(" ")): the word and the
   rest, trimmed. */
static Str split_word(Str text, Str *rest) {
    const char *space = memchr(text.data, ' ', text.length);
    if (space == nullptr) {
        *rest = (Str){ text.data + text.length, 0 };
        return text;
    }
    size_t at = (size_t)(space - text.data);
    *rest = nasm_trim(str_slice(text, at + 1, text.length));
    return str_slice(text, 0, at);
}

/* The length of a name at the start of `text`: an optional $, a letter, _ . ? or @, then
   name characters. 0 when `text` does not start with one. */
static size_t name_length(Str text) {
    size_t at = text.length > 0 && text.data[0] == '$' ? 1 : 0;
    if (at >= text.length) {
        return 0;
    }
    char c = text.data[at];
    if (!(nasm_is_name_start(c) || c == '?')) {
        return 0;
    }
    at += 1;
    while (at < text.length && nasm_is_name_char(text.data[at])) {
        at += 1;
    }
    return at;
}

/* Splits at `separator` outside strings, brackets, parentheses and braces; parts trimmed. */
static bool split_top(Arena *arena, Str text, char separator, Vec *parts, Error *error) {
    vec_init(parts, arena, sizeof(Str));
    int depth = 0;
    size_t start = 0;
    size_t at = 0;
    while (at < text.length) {
        char c = text.data[at];
        if (c == '\'' || c == '"' || c == '`') {
            if (!nasm_string_end(text, at, &at, error)) {
                return false;
            }
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            depth += 1;
        } else if (c == ')' || c == ']' || c == '}') {
            depth -= 1;
        }
        if (c == separator && depth == 0) {
            *(Str *)vec_push(parts) = nasm_trim(str_slice(text, start, at));
            start = at + 1;
        }
        at += 1;
    }
    *(Str *)vec_push(parts) = nasm_trim(str_slice(text, start, text.length));
    return true;
}

static bool is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'
           || (unsigned char)c >= 0x80;
}

/* A leading run of ASCII letters that ends at a word boundary, and the spaces after it. */
static size_t keyword_prefix_length(Str text, size_t *letters) {
    size_t at = 0;
    while (at < text.length && ((text.data[at] | 0x20) >= 'a' && (text.data[at] | 0x20) <= 'z')) {
        at += 1;
    }
    if (at == 0 || (at < text.length && is_word_char(text.data[at]))) {
        return 0;
    }
    *letters = at;
    while (at < text.length && nasm_is_space(text.data[at])) {
        at += 1;
    }
    return at;
}

/* "ds:" before a memory operand or inside the brackets: the segment register and the
   length taken, or 0. With `before_bracket`, a '[' must follow. */
static size_t segment_override(Str text, NasmRegister *segment, bool before_bracket) {
    if (text.length < 3) {
        return 0;
    }
    NasmRegister reg;
    if (!nasm_register_find(str_slice(text, 0, 2), &reg) || reg.bank != NASM_BANK_SEGMENT) {
        return 0;
    }
    size_t at = 2;
    while (at < text.length && nasm_is_space(text.data[at])) {
        at += 1;
    }
    if (at >= text.length || text.data[at] != ':') {
        return 0;
    }
    at += 1;
    while (at < text.length && nasm_is_space(text.data[at])) {
        at += 1;
    }
    if (before_bracket && (at >= text.length || text.data[at] != '[')) {
        return 0;
    }
    *segment = reg;
    return at;
}

/* ------------------------------------------------------------------ the parser */

void nasm_parser_init(NasmLineParser *parser, Arena *arena) {
    *parser = (NasmLineParser){ .arena = arena };
    nasm_keywords_init(&parser->keywords, arena);
}

static bool is_keyword(const NasmLineParser *parser, Str lower) {
    return nasm_is_mnemonic(&parser->keywords, lower) || nasm_is_prefix(lower)
           || nasm_data_size(lower) > 0 || nasm_reserve_size(lower) > 0
           || nasm_is_directive_word(lower) || str_equal(lower, STR_LIT("times"))
           || str_equal(lower, STR_LIT("incbin"));
}

static bool parse_expression(NasmLineParser *parser, Str text, NasmExpr *expr, Error *error) {
    NasmNames names = { .local_parent = parser->parent, .registers = true };
    return nasm_expr_parse(parser->arena, text, names, expr, error);
}

static const NasmLabel *make_label(NasmLineParser *parser, Str name, bool has_colon,
                                   bool is_equ) {
    if (str_starts_with(name, STR_LIT("$"))) {
        name = str_slice(name, 1, name.length);
    }
    NasmLabel *label = arena_alloc(parser->arena, sizeof *label);
    label->is_special = str_starts_with(name, STR_LIT(".."));
    label->is_local = str_starts_with(name, STR_LIT(".")) && !label->is_special;
    label->has_colon = has_colon;
    label->name = label->is_local
                      ? str_format(parser->arena, "%.*s%.*s", STR_PRINT(parser->parent),
                                   STR_PRINT(name))
                      : name;
    if (!label->is_local && !label->is_special && !is_equ) {
        parser->parent = label->name;
    }
    return label;
}

static void update_directive_state(NasmLineParser *parser, const NasmOperation *directive) {
    if (!str_equal(directive->word, STR_LIT("default"))) {
        return;
    }
    Str words = nasm_lower(parser->arena, directive->args);
    bool has_rel = false;
    bool has_abs = false;
    size_t at = 0;
    while (at < words.length) {
        while (at < words.length && nasm_is_space(words.data[at])) {
            at += 1;
        }
        size_t start = at;
        while (at < words.length && !nasm_is_space(words.data[at])) {
            at += 1;
        }
        Str word = str_slice(words, start, at);
        has_rel = has_rel || str_equal(word, STR_LIT("rel"));
        has_abs = has_abs || str_equal(word, STR_LIT("abs"));
    }
    if (has_rel) {
        parser->is_default_rel = true;
    } else if (has_abs) {
        parser->is_default_rel = false;
    }
}

/* ------------------------------------------------------------------ memory operands */

/* A term of a memory address: the node and whether it is added or subtracted. */
typedef struct {
    int sign;
    const NasmNode *node;
} Term;

static void flatten(Vec *terms, const NasmNode *node, int sign) {
    if (node->kind == NASM_NODE_BINARY
        && (str_equal(node->text, STR_LIT("+")) || str_equal(node->text, STR_LIT("-")))) {
        flatten(terms, node->binary.left, sign);
        flatten(terms, node->binary.right, str_equal(node->text, STR_LIT("+")) ? sign : -sign);
    } else if (node->kind == NASM_NODE_UNARY
               && (str_equal(node->text, STR_LIT("+")) || str_equal(node->text, STR_LIT("-")))) {
        flatten(terms, node->unary.operand, str_equal(node->text, STR_LIT("+")) ? sign : -sign);
    } else {
        *(Term *)vec_push(terms) = (Term){ sign, node };
    }
}

/* A register term, alone or times a number (rcx*8, 8*rcx). */
static bool register_term(const NasmNode *node, Str *name, int *scale) {
    if (node->kind == NASM_NODE_REGISTER) {
        *name = node->text;
        *scale = 1;
        return true;
    }
    if (node->kind != NASM_NODE_BINARY || !str_equal(node->text, STR_LIT("*"))) {
        return false;
    }
    const NasmNode *left = node->binary.left;
    const NasmNode *right = node->binary.right;
    if (left->kind == NASM_NODE_REGISTER && right->kind == NASM_NODE_NUMBER) {
        *name = left->text;
        *scale = (int)right->number;
        return true;
    }
    if (right->kind == NASM_NODE_REGISTER && left->kind == NASM_NODE_NUMBER) {
        *name = right->text;
        *scale = (int)left->number;
        return true;
    }
    return false;
}

static const NasmNode *join_terms(Arena *arena, const NasmNode *sum, Term term) {
    NasmNode *node = arena_alloc(arena, sizeof *node);
    if (sum == nullptr) {
        if (term.sign > 0) {
            return term.node;
        }
        node->kind = NASM_NODE_UNARY;
        node->text = STR_LIT("-");
        node->unary.operand = term.node;
        return node;
    }
    node->kind = NASM_NODE_BINARY;
    node->text = term.sign > 0 ? STR_LIT("+") : STR_LIT("-");
    node->binary.left = sum;
    node->binary.right = term.node;
    return node;
}

/* Separates base, index*scale and the displacement (what has no registers). */
static bool decompose(Arena *arena, const NasmNode *root, NasmMemory *memory, Error *error) {
    Vec terms;
    vec_init(&terms, arena, sizeof(Term));
    flatten(&terms, root, 1);
    const NasmNode *displacement = nullptr;
    memory->scale = 1;
    for (size_t i = 0; i < terms.count; i++) {
        Term term = *(Term *)vec_at(&terms, i);
        Str name;
        int scale;
        if (register_term(term.node, &name, &scale)) {
            if (term.sign < 0) {
                error_set(error, "registrador subtraido em operando de memoria");
                return false;
            }
            NasmRegister *reg = arena_alloc(arena, sizeof *reg);
            nasm_register_find(name, reg);
            if (scale == 1 && memory->base == nullptr) {
                memory->base = reg;
            } else if (memory->index == nullptr) {
                memory->index = reg;
                memory->scale = scale;
            } else {
                error_set(error, "registradores demais em operando de memoria");
                return false;
            }
            continue;
        }
        if (nasm_node_has_register(term.node)) {
            error_set(error, "registrador em posicao invalida no operando de memoria");
            return false;
        }
        displacement = join_terms(arena, displacement, term);
    }
    if (displacement != nullptr) {
        NasmExpr *expr = arena_alloc(arena, sizeof *expr);
        *expr = (NasmExpr){ nasm_node_text(arena, displacement), displacement };
        memory->displacement = expr;
    }
    return true;
}

/* The size keywords and `rel`/`abs` allowed right after '['. */
static bool is_memory_keyword(Str lower) {
    static const char *const words[] = { "rel", "abs", "byte", "word", "dword", "qword",
                                         "nosplit" };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
        if (str_equal(lower, str_from_cstr(words[i]))) {
            return true;
        }
    }
    return false;
}

static bool parse_memory(NasmLineParser *parser, Str inner, NasmOperand *operand, Error *error) {
    inner = nasm_trim(inner);
    int explicit_rel = -1;              /* -1: not written; 0: abs; 1: rel */
    for (;;) {
        size_t letters;
        size_t length = keyword_prefix_length(inner, &letters);
        if (length == 0) {
            break;
        }
        Str word = nasm_lower(parser->arena, str_slice(inner, 0, letters));
        if (!is_memory_keyword(word)) {
            break;
        }
        if (str_equal(word, STR_LIT("rel")) || str_equal(word, STR_LIT("abs"))) {
            explicit_rel = str_equal(word, STR_LIT("rel"));
        }
        inner = str_slice(inner, length, inner.length);
    }
    NasmRegister segment;
    size_t override = segment_override(inner, &segment, false);
    if (override > 0) {
        NasmRegister *copy = arena_alloc(parser->arena, sizeof *copy);
        *copy = segment;
        operand->memory.segment = copy;
        inner = str_slice(inner, override, inner.length);
    }
    NasmExpr expr;
    if (!parse_expression(parser, inner, &expr, error)
        || !decompose(parser->arena, expr.root, &operand->memory, error)) {
        return false;
    }
    NasmMemory *memory = &operand->memory;
    if (memory->base != nullptr && memory->base->bank == NASM_BANK_IP) {
        memory->is_rip_relative = true;
    } else if (memory->base == nullptr && memory->index == nullptr) {
        memory->is_rip_relative = explicit_rel < 0 ? parser->is_default_rel : explicit_rel == 1;
    }
    return true;
}

/* ------------------------------------------------------------------ operands */

/* Size keywords, strict, short/near/far and `to` before an operand. */
static Str take_operand_keywords(NasmLineParser *parser, Str rest, NasmOperand *operand) {
    for (;;) {
        size_t letters;
        size_t length = keyword_prefix_length(rest, &letters);
        if (length == 0) {
            return rest;
        }
        Str word = nasm_lower(parser->arena, str_slice(rest, 0, letters));
        if (nasm_size_keyword(word) > 0) {
            operand->size = nasm_size_keyword(word);
        } else if (str_equal(word, STR_LIT("strict"))) {
            operand->is_strict = true;
        } else if (str_equal(word, STR_LIT("short"))) {
            operand->jump = NASM_JUMP_SHORT;
        } else if (str_equal(word, STR_LIT("near"))) {
            operand->jump = NASM_JUMP_NEAR;
        } else if (str_equal(word, STR_LIT("far"))) {
            operand->jump = NASM_JUMP_FAR;
        } else if (!str_equal(word, STR_LIT("to"))) {
            return rest;
        }
        rest = str_slice(rest, length, rest.length);
    }
}

static bool parse_operand(NasmLineParser *parser, Str text, NasmOperand *operand, Error *error) {
    if (text.length == 0) {
        error_set(error, "operando vazio");
        return false;
    }
    *operand = (NasmOperand){ 0 };
    Str rest = nasm_trim(take_operand_keywords(parser, text, operand));
    NasmRegister segment;
    size_t override = segment_override(rest, &segment, true);
    if (override > 0) {
        NasmRegister *copy = arena_alloc(parser->arena, sizeof *copy);
        *copy = segment;
        operand->memory.segment = copy;
        rest = str_slice(rest, override, rest.length);
    }
    if (str_starts_with(rest, STR_LIT("["))) {
        if (!str_ends_with(rest, STR_LIT("]"))) {
            error_set(error, "operando de memoria mal formado: %.*s",
                      STR_PRINT(nasm_quote(parser->arena, text)));
            return false;
        }
        operand->kind = NASM_OPERAND_MEMORY;
        operand->text = text;
        return parse_memory(parser, str_slice(rest, 1, rest.length - 1), operand, error);
    }
    NasmRegister reg;
    if (nasm_register_find(rest, &reg) && operand->size == 0) {
        operand->kind = NASM_OPERAND_REGISTER;
        operand->reg = reg;
        operand->text = rest;
        return true;
    }
    operand->kind = NASM_OPERAND_IMMEDIATE;
    if (!parse_expression(parser, rest, &operand->expr, error)) {
        return false;
    }
    operand->text = operand->expr.text;
    return true;
}

/* ------------------------------------------------------------------ data */

/* Whether `text` holds the word "dup" (any case) between word boundaries. */
static bool has_dup(Str text) {
    for (size_t i = 0; i + 3 <= text.length; i++) {
        if (nasm_equal_ignoring_case(str_slice(text, i, i + 3), STR_LIT("dup"))
            && (i == 0 || !is_word_char(text.data[i - 1]))
            && (i + 3 == text.length || !is_word_char(text.data[i + 3]))) {
            return true;
        }
    }
    return false;
}

/* __float32__(...) and friends, maybe after a sign: a float item. */
static bool is_float_function(Str part) {
    size_t at = 0;
    if (at < part.length && (part.data[at] == '+' || part.data[at] == '-')) {
        at += 1;
    }
    while (at < part.length && nasm_is_space(part.data[at])) {
        at += 1;
    }
    Str rest = str_slice(part, at, part.length);
    return (rest.length >= 7 && nasm_equal_ignoring_case(str_slice(rest, 0, 7), STR_LIT("__float")))
           || (rest.length >= 8
               && nasm_equal_ignoring_case(str_slice(rest, 0, 8), STR_LIT("__?float")));
}

static bool parse_data_items(NasmLineParser *parser, Str text, NasmOperation *op, Error *error) {
    Vec parts;
    if (!split_top(parser->arena, text, ',', &parts, error)) {
        return false;
    }
    NasmDataItem *items = arena_alloc(parser->arena, parts.count * sizeof *items);
    for (size_t i = 0; i < parts.count; i++) {
        Str part = *(Str *)vec_at(&parts, i);
        NasmDataItem *item = &items[i];
        item->text = part;
        size_t end = 0;
        if (part.length == 0) {
            error_set(error, "item de dado vazio");
            return false;
        }
        char first = part.data[0];
        if (str_equal(part, STR_LIT("?"))) {
            item->kind = NASM_ITEM_UNINITIALIZED;
        } else if ((first == '\'' || first == '"' || first == '`')
                   && nasm_string_end(part, 0, &end, error) && end == part.length) {
            item->kind = NASM_ITEM_STRING;
            item->bytes = nasm_string_decode(parser->arena, part);
        } else if ((first == '\'' || first == '"' || first == '`') && end == 0) {
            return false;               /* the string never ends: nasm_string_end said why */
        } else if (nasm_is_float_literal(part) || is_float_function(part)) {
            item->kind = NASM_ITEM_FLOAT;
        } else if (has_dup(part)) {
            error_set(error, "dup nao suportado");
            return false;
        } else {
            item->kind = NASM_ITEM_EXPR;
            if (!parse_expression(parser, part, &item->expr, error)) {
                return false;
            }
        }
    }
    op->items = items;
    op->item_count = parts.count;
    return true;
}

static uint64_t data_item_size(const NasmDataItem *item, int unit) {
    if (item->kind != NASM_ITEM_STRING) {
        return (uint64_t)unit;
    }
    uint64_t length = item->bytes.length;
    return unit == 1 ? length : (length + (uint64_t)unit - 1) / (uint64_t)unit * (uint64_t)unit;
}

uint64_t nasm_data_size_once(const NasmOperation *data) {
    uint64_t total = 0;
    for (size_t i = 0; i < data->item_count; i++) {
        total += data_item_size(&data->items[i], data->unit);
    }
    return total;
}

/* ------------------------------------------------------------------ operations */

/* "N db 0" -> "N" and "db 0": the body starts at the first keyword outside parentheses. */
static bool split_times(NasmLineParser *parser, Str rest, Str *count, Str *body, Error *error) {
    int depth = 0;
    size_t at = 0;
    while (at < rest.length) {
        char c = rest.data[at];
        if (c == '(' || c == ')') {
            depth += c == '(' ? 1 : -1;
            at += 1;
            continue;
        }
        if (!(nasm_is_name_start(c) || c == '?' || c == '$')) {
            at += 1;
            continue;
        }
        size_t end = at + 1;
        while (end < rest.length && nasm_is_name_char(rest.data[end])) {
            end += 1;
        }
        Str word = nasm_lower(parser->arena, str_slice(rest, at, end));
        if (depth == 0 && at > 0 && is_keyword(parser, word)
            && !str_equal(word, STR_LIT("times"))) {
            *count = nasm_trim(str_slice(rest, 0, at));
            *body = nasm_trim(str_slice(rest, at, rest.length));
            return true;
        }
        at = end;
    }
    error_set(error, "times sem corpo");
    return false;
}

static bool parse_instruction(NasmLineParser *parser, Str word, Str rest, NasmOperation *op,
                              Error *error) {
    Vec prefixes;
    vec_init(&prefixes, parser->arena, sizeof(Str));
    Str lower = nasm_lower(parser->arena, word);
    while (nasm_is_prefix(lower) && !nasm_is_mnemonic(&parser->keywords, lower)) {
        *(Str *)vec_push(&prefixes) = lower;
        word = split_word(rest, &rest);
        lower = nasm_lower(parser->arena, word);
    }
    /* `wait` is both a prefix and an instruction: a prefix when a mnemonic follows. */
    if (nasm_is_prefix(lower) && rest.length > 0) {
        Str ignored;
        Str next = nasm_lower(parser->arena, split_word(rest, &ignored));
        size_t space = 0;
        while (space < next.length && !nasm_is_space(next.data[space])) {
            space += 1;
        }
        if (nasm_is_mnemonic(&parser->keywords, str_slice(next, 0, space))) {
            *(Str *)vec_push(&prefixes) = lower;
            word = split_word(rest, &rest);
            lower = nasm_lower(parser->arena, word);
        }
    }
    if (!nasm_is_mnemonic(&parser->keywords, lower)) {
        error_set(error, "instrucao desconhecida: %.*s", STR_PRINT(nasm_quote(parser->arena, word)));
        return false;
    }
    op->kind = NASM_OP_INSTRUCTION;
    op->word = lower;
    op->prefixes = prefixes.items;
    op->prefix_count = prefixes.count;
    if (rest.length == 0) {
        return true;
    }
    Vec parts;
    if (!split_top(parser->arena, rest, ',', &parts, error)) {
        return false;
    }
    NasmOperand *operands = arena_alloc(parser->arena, parts.count * sizeof *operands);
    for (size_t i = 0; i < parts.count; i++) {
        if (!parse_operand(parser, *(Str *)vec_at(&parts, i), &operands[i], error)) {
            return false;
        }
    }
    op->operands = operands;
    op->operand_count = parts.count;
    return true;
}

static bool parse_operation(NasmLineParser *parser, Str text, NasmOperation *op, Error *error) {
    Str rest;
    Str word = split_word(text, &rest);
    Str lower = nasm_lower(parser->arena, word);
    if (str_equal(lower, STR_LIT("times"))) {
        Str count;
        Str body;
        NasmExpr *times = arena_alloc(parser->arena, sizeof *times);
        if (!split_times(parser, rest, &count, &body, error)
            || !parse_expression(parser, count, times, error)) {
            return false;
        }
        op->times = times;
        word = split_word(body, &rest);
        lower = nasm_lower(parser->arena, word);
    }
    if (nasm_data_size(lower) > 0) {
        op->kind = NASM_OP_DATA;
        op->word = lower;
        op->unit = nasm_data_size(lower);
        return parse_data_items(parser, rest, op, error);
    }
    if (nasm_reserve_size(lower) > 0) {
        op->kind = NASM_OP_RESERVE;
        op->word = lower;
        op->unit = nasm_reserve_size(lower);
        return parse_expression(parser, rest, &op->count, error);
    }
    if (str_equal(lower, STR_LIT("incbin"))) {
        op->kind = NASM_OP_INCBIN;
        op->args = rest;
        return true;
    }
    if (nasm_is_directive_word(lower) && op->times == nullptr) {
        op->kind = NASM_OP_DIRECTIVE;
        op->word = lower;
        op->args = rest;
        update_directive_state(parser, op);
        return true;
    }
    return parse_instruction(parser, word, rest, op, error);
}

/* Reads the label and operation of a non-empty line into `statement`. */
static bool parse_text(NasmLineParser *parser, Str text, NasmStatement *statement,
                       Error *error) {
    NasmOperation *op = &statement->op;
    if (str_starts_with(text, STR_LIT("["))) {
        if (!str_ends_with(text, STR_LIT("]"))) {
            error_set(error, "diretiva entre colchetes sem ']'");
            return false;
        }
        Str args;
        Str name = split_word(nasm_trim(str_slice(text, 1, text.length - 1)), &args);
        *op = (NasmOperation){ .kind = NASM_OP_DIRECTIVE, .word = nasm_lower(parser->arena, name),
                               .args = args, .is_bracketed = true };
        update_directive_state(parser, op);
        return true;
    }
    size_t first_length = name_length(text);
    if (first_length == 0) {
        error_set(error, "linha nao comeca com identificador");
        return false;
    }
    Str first = str_slice(text, 0, first_length);
    Str rest = str_slice(text, first_length, text.length);
    if (str_starts_with(rest, STR_LIT(":")) && !str_starts_with(rest, STR_LIT("::"))) {
        statement->label = make_label(parser, first, true, false);
        Str body = nasm_trim(str_slice(rest, 1, rest.length));
        return body.length == 0 || parse_operation(parser, body, op, error);
    }
    rest = nasm_trim(rest);
    if (is_keyword(parser, nasm_lower(parser->arena, first))) {
        return parse_operation(parser, text, op, error);
    }
    if (rest.length == 0) {
        statement->label = make_label(parser, first, false, false);   /* a label without ':' */
        return true;
    }
    size_t next_length = name_length(rest);
    Str next = nasm_lower(parser->arena, str_slice(rest, 0, next_length));
    if (next_length > 0 && str_equal(next, STR_LIT("equ"))) {
        statement->label = make_label(parser, first, false, true);
        op->kind = NASM_OP_EQU;
        return parse_expression(parser, str_slice(rest, next_length, rest.length), &op->value,
                                error);
    }
    if (is_keyword(parser, next)) {
        statement->label = make_label(parser, first, false, false);
        return parse_operation(parser, rest, op, error);
    }
    error_set(error, "instrucao desconhecida: %.*s", STR_PRINT(nasm_quote(parser->arena, first)));
    return false;
}

NasmStatement nasm_parse_line(NasmLineParser *parser, const NasmLine *line) {
    NasmStatement statement = { .line = line };
    Str text = nasm_trim(nasm_strip_comment(line->text));
    if (text.length == 0) {
        return statement;
    }
    Error error;
    if (!parse_text(parser, text, &statement, &error)) {
        statement.op = (NasmOperation){ .kind = NASM_OP_UNKNOWN, .text = text,
                                        .reason = str_copy(parser->arena,
                                                           str_from_cstr(error.message)) };
    }
    return statement;
}

Vec nasm_parse_lines(Arena *arena, const Vec *lines) {
    NasmLineParser parser;
    nasm_parser_init(&parser, arena);
    Vec statements;
    vec_init(&statements, arena, sizeof(NasmStatement));
    for (size_t i = 0; i < lines->count; i++) {
        const NasmLine *line = vec_at(lines, i);
        if (nasm_trim(line->text).length > 0) {
            *(NasmStatement *)vec_push(&statements) = nasm_parse_line(&parser, line);
        }
    }
    return statements;
}

Vec nasm_directive_names(Arena *arena, Str args) {
    Vec names;
    vec_init(&names, arena, sizeof(Str));
    size_t start = 0;
    while (start <= args.length) {
        const char *comma = memchr(args.data + start, ',', args.length - start);
        size_t end_of_part = comma != nullptr ? (size_t)(comma - args.data) : args.length;
        Str part = str_slice(args, start, end_of_part);
        start = end_of_part + 1;
        const char *colon = memchr(part.data, ':', part.length);
        if (colon != nullptr) {
            part = str_slice(part, 0, (size_t)(colon - part.data));
        }
        part = nasm_trim(part);
        size_t end = 0;
        while (end < part.length && !nasm_is_space(part.data[end])) {
            end += 1;
        }
        if (end > 0) {
            *(Str *)vec_push(&names) = str_slice(part, 0, end);
        }
    }
    return names;
}
