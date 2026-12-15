/*
 * nasm/expr.c — reading and computing NASM expressions. See expr.h.
 *
 * Reading has two steps: the text is cut into tokens, then a recursive descent parser builds
 * the tree, one function per precedence level, from the lowest (`||`) to the highest (unary
 * operators and atoms). The precedence is NASM's, from its manual, section 3.5.
 */
#include "nasm/expr.h"

#include <string.h>

#include "nasm/registers.h"
#include "nasm/text.h"

/* ------------------------------------------------------------------ numbers */

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_hex_digit(char c) {
    return is_digit(c) || ((c | 0x20) >= 'a' && (c | 0x20) <= 'f');
}

static int digit_value(char c) {
    if (is_digit(c)) {
        return c - '0';
    }
    if ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') {
        return (c | 0x20) - 'a' + 10;
    }
    return 99;
}

/* Digits in `base`, as Python's int(text, base) reads them (a prefix such as 0x matching
   the base is allowed); arithmetic wraps at 64 bits. False on anything else. */
static bool parse_digits(Str text, int base, uint64_t *value) {
    if (text.length >= 2 && text.data[0] == '0') {
        char prefix = text.data[1];
        if ((base == 16 && prefix == 'x') || (base == 8 && prefix == 'o')
            || (base == 2 && prefix == 'b')) {
            text = str_slice(text, 2, text.length);
        }
    }
    if (text.length == 0) {
        return false;
    }
    uint64_t result = 0;
    for (size_t i = 0; i < text.length; i++) {
        int digit = digit_value(text.data[i]);
        if (digit >= base) {
            return false;
        }
        result = result * (uint64_t)base + (uint64_t)digit;
    }
    *value = result;
    return true;
}

static bool all_in(Str text, const char *allowed) {
    for (size_t i = 0; i < text.length; i++) {
        if (strchr(allowed, text.data[i]) == nullptr) {
            return false;
        }
    }
    return true;
}

/* The base a number's form selects, and the digits without the prefix or suffix. */
static int number_base(Str t, Str *digits) {
    size_t n = t.length;
    if (t.data[0] == '$') {
        *digits = str_slice(t, 1, n);
        return 16;
    }
    /* The h suffix wins over a prefix: 0B800h is hexadecimal, not 0b + "800h". */
    if (t.data[n - 1] == 'h' && n > 1 && all_in(str_slice(t, 0, n - 1), "0123456789abcdef")) {
        *digits = str_slice(t, 0, n - 1);
        return 16;
    }
    if (n > 2 && t.data[0] == '0' && strchr("xhobqytd", t.data[1]) != nullptr) {
        *digits = str_slice(t, 2, n);
        switch (t.data[1]) {
        case 'x':
        case 'h':
            return 16;
        case 'o':
        case 'q':
            return 8;
        case 'b':
        case 'y':
            return 2;
        default:
            return 10;
        }
    }
    Str body = str_slice(t, 0, n - 1);
    char suffix = t.data[n - 1];
    *digits = body;
    if (suffix == 'h' || suffix == 'x') {
        return 16;
    }
    if (suffix == 'q' || suffix == 'o') {
        return 8;
    }
    if ((suffix == 'b' || suffix == 'y') && all_in(body, "01")) {
        return 2;
    }
    if ((suffix == 'd' || suffix == 't') && body.length > 0 && all_in(body, "0123456789")) {
        return 10;
    }
    *digits = t;
    return 10;
}

bool nasm_parse_number(Str token, uint64_t *value, Error *error) {
    Arena scratch;
    arena_init(&scratch, 256);
    char *clean = arena_alloc(&scratch, token.length + 1);
    size_t length = 0;
    for (size_t i = 0; i < token.length; i++) {
        char c = token.data[i];
        if (c != '_') {
            clean[length++] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
        }
    }
    bool ok = false;
    if (length > 0) {
        Str digits;
        int base = number_base((Str){ clean, length }, &digits);
        ok = parse_digits(digits, base, value);
    }
    if (!ok) {
        error_set(error, "numero invalido: %.*s", STR_PRINT(nasm_quote(&scratch, token)));
    }
    arena_free(&scratch);
    return ok;
}

/* ------------------------------------------------------------------ float literals */

/* Moves past a run of characters accepted by `accept`; returns how many there were. */
static size_t skip_while(Str t, size_t *at, bool (*accept)(char)) {
    size_t start = *at;
    while (*at < t.length && accept(t.data[*at])) {
        *at += 1;
    }
    return *at - start;
}

static bool is_digit_or_underscore(char c) {
    return is_digit(c) || c == '_';
}

static bool is_hex_or_underscore(char c) {
    return is_hex_digit(c) || c == '_';
}

static char char_at(Str t, size_t at) {
    return at < t.length ? t.data[at] : '\0';
}

/* An exponent: a letter from `letters`, an optional sign, digits. Moves *at only when the
   whole exponent is there. */
static bool skip_exponent(Str t, size_t *at, const char *letters) {
    size_t probe = *at;
    char c = char_at(t, probe);
    if (c == '\0' || strchr(letters, c) == nullptr) {
        return false;
    }
    probe += 1;
    if (char_at(t, probe) == '+' || char_at(t, probe) == '-') {
        probe += 1;
    }
    if (!is_digit(char_at(t, probe))) {
        return false;
    }
    skip_while(t, &probe, is_digit);
    *at = probe;
    return true;
}

/* 1.5, 1.5e3, 1e3 or 0x1.8p3, filling all of `t`. */
static bool is_float_form(Str t) {
    size_t at = 0;
    if (char_at(t, 0) == '0' && (char_at(t, 1) == 'x' || char_at(t, 1) == 'X')) {
        at = 2;
        skip_while(t, &at, is_hex_or_underscore);
        if (char_at(t, at) != '.') {
            return false;
        }
        at += 1;
        skip_while(t, &at, is_hex_or_underscore);
        skip_exponent(t, &at, "pP");
        return at == t.length;
    }
    if (!is_digit(char_at(t, 0))) {
        return false;
    }
    skip_while(t, &at, is_digit_or_underscore);
    if (char_at(t, at) == '.') {
        at += 1;
        skip_while(t, &at, is_digit_or_underscore);
        skip_exponent(t, &at, "eE");
        return at == t.length;
    }
    return skip_exponent(t, &at, "eE") && at == t.length;
}

static bool is_special_float_name(Str name) {
    static const char *const names[] = { "__infinity__", "__qnan__", "__snan__",
                                         "__?infinity?__", "__?qnan?__", "__?snan?__" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (nasm_equal_ignoring_case(name, str_from_cstr(names[i]))) {
            return true;
        }
    }
    return false;
}

bool nasm_is_float_literal(Str text) {
    Str t = nasm_trim(text);
    size_t start = 0;
    while (start < t.length && (t.data[start] == '+' || t.data[start] == '-')) {
        start += 1;
    }
    t = nasm_trim(str_slice(t, start, t.length));
    return is_float_form(t) || is_special_float_name(t);
}

/* ------------------------------------------------------------------ tokens */

typedef enum : uint8_t {
    TOKEN_NUMBER,
    TOKEN_STRING,
    TOKEN_SECTION_BASE,         /* $$ */
    TOKEN_NAME,                 /* a symbol, register or keyword, maybe with a leading $ */
    TOKEN_HERE,                 /* $ */
    TOKEN_OPERATOR,
} TokenKind;

typedef struct {
    TokenKind kind;
    Str text;
} Token;

static bool is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '_'
           || (unsigned char)c >= 0x80;
}

static bool is_alnum_or_underscore(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '_';
}

/* The end of a number token starting at `start`, or `start` when there is none. The forms are
   tried in order and the first that fits wins: hex with 0x (maybe a hex float), a decimal
   float, a float with only an exponent, $ followed by hex digits, digits and letters. */
static size_t number_token_end(Str t, size_t start) {
    size_t at = start;
    char c = char_at(t, start);
    if (c == '0' && (char_at(t, start + 1) == 'x' || char_at(t, start + 1) == 'X')) {
        at = start + 2;
        skip_while(t, &at, is_hex_or_underscore);
        if (char_at(t, at) == '.') {
            at += 1;
            skip_while(t, &at, is_hex_or_underscore);
        }
        skip_exponent(t, &at, "pP");
        return at;
    }
    if (c == '$') {
        if (!is_digit(char_at(t, start + 1))) {
            return start;
        }
        at = start + 1;
        skip_while(t, &at, is_hex_or_underscore);
        return at;
    }
    if (!is_digit(c)) {
        return start;
    }
    at = start;
    skip_while(t, &at, is_digit_or_underscore);
    if (char_at(t, at) == '.') {
        at += 1;
        skip_while(t, &at, is_digit_or_underscore);
        skip_exponent(t, &at, "eE");
        return at;
    }
    size_t exponent = at;
    if (skip_exponent(t, &exponent, "eE") && !is_word_char(char_at(t, exponent))) {
        return exponent;
    }
    at = start;
    skip_while(t, &at, is_alnum_or_underscore);
    return at;
}

/* The end of a name token: an optional $, then a name, or ? followed by name characters. */
static size_t name_token_end(Str t, size_t start) {
    size_t at = start + (char_at(t, start) == '$' ? 1 : 0);
    char c = char_at(t, at);
    if (c != '\0' && nasm_is_name_start(c)) {
        at += 1;
    } else if (c == '?' && at + 1 < t.length && nasm_is_name_char(t.data[at + 1])) {
        at += 2;
    } else {
        return start;
    }
    while (at < t.length && nasm_is_name_char(t.data[at])) {
        at += 1;
    }
    return at;
}

static size_t operator_length(Str t, size_t at) {
    static const char *const longer[] = { "<<<", ">>>", "<<", ">>", "//", "%%", "==", "!=",
                                          "<>", "<=", ">=", "&&", "||", "^^" };
    Str rest = str_slice(t, at, t.length);
    for (size_t i = 0; i < sizeof longer / sizeof longer[0]; i++) {
        if (str_starts_with(rest, str_from_cstr(longer[i]))) {
            return strlen(longer[i]);
        }
    }
    char c = t.data[at];
    return c != '\0' && strchr("-+*/%&|^~!()<>=?:", c) != nullptr ? 1 : 0;
}

/* The length in bytes of the UTF-8 character that starts with `lead`. */
static size_t utf8_length(unsigned char lead) {
    return lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
}

static bool tokenize(Arena *arena, Str t, Vec *tokens, Error *error) {
    vec_init(tokens, arena, sizeof(Token));
    size_t at = 0;
    while (at < t.length) {
        char c = t.data[at];
        if (nasm_is_space(c)) {
            at += 1;
            continue;
        }
        Token token = { 0 };
        size_t end = at;
        if (c == '\'' || c == '"' || c == '`') {
            if (!nasm_string_end(t, at, &end, error)) {
                return false;
            }
            token.kind = TOKEN_STRING;
        } else if ((end = number_token_end(t, at)) > at) {
            token.kind = TOKEN_NUMBER;
        } else if (c == '$' && char_at(t, at + 1) == '$') {
            end = at + 2;
            token.kind = TOKEN_SECTION_BASE;
        } else if ((end = name_token_end(t, at)) > at) {
            token.kind = TOKEN_NAME;
        } else if (c == '$') {
            end = at + 1;
            token.kind = TOKEN_HERE;
        } else if (operator_length(t, at) > 0) {
            end = at + operator_length(t, at);
            token.kind = TOKEN_OPERATOR;
        } else {
            size_t length = utf8_length((unsigned char)c);
            Str bad = str_slice(t, at, at + length <= t.length ? at + length : t.length);
            error_set(error, "caractere inesperado %.*s em %.*s", STR_PRINT(nasm_quote(arena, bad)),
                      STR_PRINT(nasm_quote(arena, t)));
            return false;
        }
        token.text = str_slice(t, at, end);
        *(Token *)vec_push(tokens) = token;
        at = end;
    }
    return true;
}

/* ------------------------------------------------------------------ parser */

typedef struct {
    Arena *arena;
    Str text;
    const Token *tokens;
    size_t count;
    size_t at;
    NasmNames names;
    Error *error;
} Parser;

static const Token *peek(const Parser *parser) {
    return parser->at < parser->count ? &parser->tokens[parser->at] : nullptr;
}

static bool peek_operator(const Parser *parser, const char *op) {
    const Token *token = peek(parser);
    return token != nullptr && token->kind == TOKEN_OPERATOR && str_equal(token->text, str_from_cstr(op));
}

static const Token *take(Parser *parser) {
    const Token *token = peek(parser);
    if (token == nullptr) {
        error_set(parser->error, "fim inesperado em %.*s",
                  STR_PRINT(nasm_quote(parser->arena, parser->text)));
        return nullptr;
    }
    parser->at += 1;
    return token;
}

/* Takes the operator `op` or fails with "esperado 'op' em ...". */
static bool expect_operator(Parser *parser, const char *op) {
    const Token *token = take(parser);
    if (token == nullptr) {
        return false;
    }
    if (token->kind != TOKEN_OPERATOR || !str_equal(token->text, str_from_cstr(op))) {
        error_set(parser->error, "esperado '%s' em %.*s", op,
                  STR_PRINT(nasm_quote(parser->arena, parser->text)));
        return false;
    }
    return true;
}

static NasmNode *new_node(Parser *parser, NasmNodeKind kind) {
    NasmNode *node = arena_alloc(parser->arena, sizeof *node);
    node->kind = kind;
    return node;
}

static const NasmNode *unary_node(Parser *parser, Str op, const NasmNode *operand) {
    NasmNode *node = new_node(parser, NASM_NODE_UNARY);
    node->text = op;
    node->unary.operand = operand;
    return node;
}

/* The binary operators of each precedence level, lowest first. */
static const char *const binary_levels[][8] = {
    { "||" },
    { "^^" },
    { "&&" },
    { "==", "!=", "<>", "<", ">", "<=", ">=", "=" },
    { "|" },
    { "^" },
    { "&" },
    { "<<", ">>", "<<<", ">>>" },
    { "+", "-" },
    { "*", "/", "//", "%", "%%" },
};
constexpr size_t BINARY_LEVEL_COUNT = sizeof binary_levels / sizeof binary_levels[0];

static bool is_operator_of_level(const Token *token, size_t level) {
    if (token == nullptr || token->kind != TOKEN_OPERATOR) {
        return false;
    }
    for (size_t i = 0; i < 8 && binary_levels[level][i] != nullptr; i++) {
        if (str_equal(token->text, str_from_cstr(binary_levels[level][i]))) {
            return true;
        }
    }
    return false;
}

static const NasmNode *parse_condition(Parser *parser);

/* Functions NASM evaluates by name: __float32__(1.5), __utf16__('a'), __ilog2e__(8)... */
static bool is_function_name(Arena *arena, Str name) {
    Str lower = nasm_lower(arena, name);
    size_t start = 0;
    size_t end = lower.length;
    while (start < end && (lower.data[start] == '_' || lower.data[start] == '?')) {
        start += 1;
    }
    while (end > start && (lower.data[end - 1] == '_' || lower.data[end - 1] == '?')) {
        end -= 1;
    }
    Str core = str_slice(lower, start, end);
    return str_starts_with(core, STR_LIT("float")) || str_starts_with(core, STR_LIT("utf"))
           || str_starts_with(core, STR_LIT("ilog2"));
}

static const NasmNode *parse_name(Parser *parser, Str token) {
    bool has_dollar = token.data[0] == '$';
    Str name = has_dollar ? str_slice(token, 1, token.length) : token;
    NasmRegister reg;
    if (!has_dollar && parser->names.registers && nasm_register_find(name, &reg)) {
        NasmNode *node = new_node(parser, NASM_NODE_REGISTER);
        node->text = str_copy(parser->arena, nasm_register_name(&reg));
        return node;
    }
    if (nasm_equal_ignoring_case(name, STR_LIT("__infinity__"))
        || nasm_equal_ignoring_case(name, STR_LIT("__qnan__"))
        || nasm_equal_ignoring_case(name, STR_LIT("__snan__"))) {
        NasmNode *node = new_node(parser, NASM_NODE_FLOAT);
        node->text = name;
        return node;
    }
    if (peek_operator(parser, "(") && is_function_name(parser->arena, name)) {
        parser->at += 1;
        const NasmNode *inner = parse_condition(parser);
        if (inner == nullptr || !expect_operator(parser, ")")) {
            return nullptr;
        }
        return unary_node(parser, nasm_lower(parser->arena, name), inner);
    }
    NasmNode *node = new_node(parser, NASM_NODE_SYMBOL);
    bool is_local = str_starts_with(name, STR_LIT(".")) && !str_starts_with(name, STR_LIT(".."));
    node->text = is_local ? str_format(parser->arena, "%.*s%.*s",
                                       STR_PRINT(parser->names.local_parent), STR_PRINT(name))
                          : name;
    return node;
}

static const NasmNode *parse_atom(Parser *parser) {
    const Token *token = take(parser);
    if (token == nullptr) {
        return nullptr;
    }
    switch (token->kind) {
    case TOKEN_OPERATOR:
        if (str_equal(token->text, STR_LIT("("))) {
            const NasmNode *inner = parse_condition(parser);
            if (inner == nullptr || !expect_operator(parser, ")")) {
                return nullptr;
            }
            return inner;
        }
        break;
    case TOKEN_NUMBER: {
        if (nasm_is_float_literal(token->text)) {
            NasmNode *node = new_node(parser, NASM_NODE_FLOAT);
            node->text = token->text;
            return node;
        }
        NasmNode *node = new_node(parser, NASM_NODE_NUMBER);
        if (!nasm_parse_number(token->text, &node->number, parser->error)) {
            return nullptr;
        }
        return node;
    }
    case TOKEN_STRING: {
        NasmNode *node = new_node(parser, NASM_NODE_STRING);
        node->text = nasm_string_decode(parser->arena, token->text);
        node->quote = token->text.data[0];
        return node;
    }
    case TOKEN_SECTION_BASE:
        return new_node(parser, NASM_NODE_SECTION_BASE);
    case TOKEN_HERE:
        return new_node(parser, NASM_NODE_HERE);
    case TOKEN_NAME:
        return parse_name(parser, token->text);
    }
    error_set(parser->error, "token inesperado %.*s em %.*s",
              STR_PRINT(nasm_quote(parser->arena, token->text)),
              STR_PRINT(nasm_quote(parser->arena, parser->text)));
    return nullptr;
}

static const NasmNode *parse_unary(Parser *parser) {
    const Token *token = peek(parser);
    if (token != nullptr && token->kind == TOKEN_OPERATOR && token->text.length == 1
        && strchr("-+~!", token->text.data[0]) != nullptr) {
        parser->at += 1;
        const NasmNode *operand = parse_unary(parser);
        return operand == nullptr ? nullptr : unary_node(parser, token->text, operand);
    }
    if (token != nullptr && token->kind == TOKEN_NAME
        && nasm_equal_ignoring_case(token->text, STR_LIT("seg"))) {
        parser->at += 1;
        const NasmNode *operand = parse_unary(parser);
        return operand == nullptr ? nullptr : unary_node(parser, STR_LIT("seg"), operand);
    }
    return parse_atom(parser);
}

static const NasmNode *parse_binary(Parser *parser, size_t level) {
    if (level == BINARY_LEVEL_COUNT) {
        return parse_unary(parser);
    }
    const NasmNode *node = parse_binary(parser, level + 1);
    while (node != nullptr && is_operator_of_level(peek(parser), level)) {
        Str op = take(parser)->text;
        const NasmNode *right = parse_binary(parser, level + 1);
        if (right == nullptr) {
            return nullptr;
        }
        NasmNode *joined = new_node(parser, NASM_NODE_BINARY);
        joined->text = op;
        joined->binary.left = node;
        joined->binary.right = right;
        node = joined;
    }
    return node;
}

static const NasmNode *parse_condition(Parser *parser) {
    const NasmNode *test = parse_binary(parser, 0);
    if (test == nullptr || !peek_operator(parser, "?")) {
        return test;
    }
    parser->at += 1;
    const NasmNode *if_true = parse_condition(parser);
    if (if_true == nullptr || !expect_operator(parser, ":")) {
        return nullptr;
    }
    const NasmNode *if_false = parse_condition(parser);
    if (if_false == nullptr) {
        return nullptr;
    }
    NasmNode *node = new_node(parser, NASM_NODE_CONDITION);
    node->condition.test = test;
    node->condition.if_true = if_true;
    node->condition.if_false = if_false;
    return node;
}

bool nasm_expr_parse(Arena *arena, Str text, NasmNames names, NasmExpr *expr, Error *error) {
    text = nasm_trim(text);
    if (text.length == 0) {
        error_set(error, "expressao vazia");
        return false;
    }
    Vec tokens;
    if (!tokenize(arena, text, &tokens, error)) {
        return false;
    }
    Parser parser = {
        .arena = arena,
        .text = text,
        .tokens = tokens.items,
        .count = tokens.count,
        .names = names,
        .error = error,
    };
    const NasmNode *root = parse_condition(&parser);
    if (root == nullptr) {
        return false;
    }
    const Token *rest = peek(&parser);
    if (rest != nullptr) {
        error_set(error, "sobra %.*s em %.*s", STR_PRINT(nasm_quote(arena, rest->text)),
                  STR_PRINT(nasm_quote(arena, text)));
        return false;
    }
    *expr = (NasmExpr){ .text = text, .root = root };
    return true;
}

/* ------------------------------------------------------------------ walking the tree */

static bool needs_parentheses(const NasmNode *node) {
    return node->kind == NASM_NODE_BINARY || node->kind == NASM_NODE_CONDITION;
}

static void append_node(StrBuilder *out, const NasmNode *node);

static void append_operand(StrBuilder *out, const NasmNode *node) {
    if (needs_parentheses(node)) {
        str_builder_append_char(out, '(');
        append_node(out, node);
        str_builder_append_char(out, ')');
    } else {
        append_node(out, node);
    }
}

static void append_node(StrBuilder *out, const NasmNode *node) {
    switch (node->kind) {
    case NASM_NODE_NUMBER:
        str_builder_append_format(out, "%llu", (unsigned long long)node->number);
        break;
    case NASM_NODE_STRING:
        str_builder_append(out, nasm_quote_bytes(out->arena, node->text));
        break;
    case NASM_NODE_FLOAT:
    case NASM_NODE_SYMBOL:
    case NASM_NODE_REGISTER:
        str_builder_append(out, node->text);
        break;
    case NASM_NODE_HERE:
        str_builder_append(out, STR_LIT("$"));
        break;
    case NASM_NODE_SECTION_BASE:
        str_builder_append(out, STR_LIT("$$"));
        break;
    case NASM_NODE_UNARY:
        str_builder_append(out, node->text);
        if (node->text.length == 1) {
            append_operand(out, node->unary.operand);
        } else {
            str_builder_append_char(out, '(');
            append_node(out, node->unary.operand);
            str_builder_append_char(out, ')');
        }
        break;
    case NASM_NODE_BINARY:
        append_operand(out, node->binary.left);
        str_builder_append_format(out, " %.*s ", STR_PRINT(node->text));
        append_operand(out, node->binary.right);
        break;
    case NASM_NODE_CONDITION:
        append_operand(out, node->condition.test);
        str_builder_append(out, STR_LIT(" ? "));
        append_operand(out, node->condition.if_true);
        str_builder_append(out, STR_LIT(" : "));
        append_operand(out, node->condition.if_false);
        break;
    }
}

Str nasm_node_text(Arena *arena, const NasmNode *node) {
    StrBuilder out;
    str_builder_init(&out, arena);
    append_node(&out, node);
    return str_builder_result(&out);
}

static void collect_symbols(Vec *names, const NasmNode *node) {
    switch (node->kind) {
    case NASM_NODE_SYMBOL:
        *(Str *)vec_push(names) = node->text;
        break;
    case NASM_NODE_UNARY:
        collect_symbols(names, node->unary.operand);
        break;
    case NASM_NODE_BINARY:
        collect_symbols(names, node->binary.left);
        collect_symbols(names, node->binary.right);
        break;
    case NASM_NODE_CONDITION:
        collect_symbols(names, node->condition.test);
        collect_symbols(names, node->condition.if_true);
        collect_symbols(names, node->condition.if_false);
        break;
    default:
        break;
    }
}

Vec nasm_node_symbols(Arena *arena, const NasmNode *node) {
    Vec names;
    vec_init(&names, arena, sizeof(Str));
    collect_symbols(&names, node);
    return names;
}

bool nasm_node_has_register(const NasmNode *node) {
    switch (node->kind) {
    case NASM_NODE_REGISTER:
        return true;
    case NASM_NODE_UNARY:
        return nasm_node_has_register(node->unary.operand);
    case NASM_NODE_BINARY:
        return nasm_node_has_register(node->binary.left)
               || nasm_node_has_register(node->binary.right);
    case NASM_NODE_CONDITION:
        return nasm_node_has_register(node->condition.test)
               || nasm_node_has_register(node->condition.if_true)
               || nasm_node_has_register(node->condition.if_false);
    default:
        return false;
    }
}

/* ------------------------------------------------------------------ evaluation */

NasmValue nasm_value_number(int64_t number) {
    return (NasmValue){ .is_address = false, .number = number };
}

NasmValue nasm_value_address(Str section, int64_t offset) {
    return (NasmValue){ .is_address = true, .section = section, .number = offset };
}

static NasmEvalResult unresolved(Error *error, Str what) {
    error_set(error, "%.*s", STR_PRINT(what));
    return NASM_EVAL_UNRESOLVED;
}

static NasmEvalResult invalid(Error *error, const char *message) {
    error_set(error, "%s", message);
    return NASM_EVAL_INVALID;
}

static bool is_op(const NasmNode *node, const char *op) {
    return str_equal(node->text, str_from_cstr(op));
}

/* Arithmetic on 64-bit patterns: unsigned so overflow wraps instead of being undefined. */
static int64_t wrap(uint64_t bits) {
    return (int64_t)bits;
}

static NasmEvalResult apply_unary(const NasmNode *node, NasmValue x, NasmValue *value,
                                  Error *error) {
    if (x.is_address) {
        if (is_op(node, "+")) {
            *value = x;
            return NASM_EVAL_OK;
        }
        return unresolved(error, STR_LIT("unario sobre endereco"));
    }
    uint64_t bits = (uint64_t)x.number;
    if (is_op(node, "-")) {
        *value = nasm_value_number(wrap(0 - bits));
    } else if (is_op(node, "+")) {
        *value = x;
    } else if (is_op(node, "~")) {
        *value = nasm_value_number(wrap(~bits));
    } else if (is_op(node, "!")) {
        *value = nasm_value_number(x.number == 0);
    } else {
        return unresolved(error, node->text);     /* seg, __float32__ ... */
    }
    return NASM_EVAL_OK;
}

/* An operation where one side is an address: only address +/- number and the difference of
   two addresses in the same section have a value before linking. */
static NasmEvalResult apply_on_address(const NasmNode *node, NasmValue a, NasmValue b,
                                       NasmValue *value, Error *error) {
    uint64_t a_bits = (uint64_t)a.number;
    uint64_t b_bits = (uint64_t)b.number;
    if (is_op(node, "+") && a.is_address && !b.is_address) {
        *value = nasm_value_address(a.section, wrap(a_bits + b_bits));
    } else if (is_op(node, "+") && b.is_address && !a.is_address) {
        *value = nasm_value_address(b.section, wrap(a_bits + b_bits));
    } else if (is_op(node, "-") && a.is_address && !b.is_address) {
        *value = nasm_value_address(a.section, wrap(a_bits - b_bits));
    } else if (is_op(node, "-") && a.is_address && b.is_address && str_equal(a.section, b.section)) {
        *value = nasm_value_number(wrap(a_bits - b_bits));
    } else {
        return unresolved(error, STR_LIT("operacao sobre enderecos"));
    }
    return NASM_EVAL_OK;
}

static uint64_t shift_left(uint64_t bits, int64_t count) {
    return count >= 64 ? 0 : bits << count;
}

static NasmEvalResult apply_binary(const NasmNode *node, int64_t a, int64_t b, NasmValue *value,
                                   Error *error) {
    uint64_t ua = (uint64_t)a;
    uint64_t ub = (uint64_t)b;
    Str op = node->text;
    if (b < 0 && (str_equal(op, STR_LIT("<<")) || str_equal(op, STR_LIT("<<<"))
                  || str_equal(op, STR_LIT(">>")) || str_equal(op, STR_LIT(">>>")))) {
        return invalid(error, "deslocamento negativo");
    }
    int64_t result;
    if (is_op(node, "+")) {
        result = wrap(ua + ub);
    } else if (is_op(node, "-")) {
        result = wrap(ua - ub);
    } else if (is_op(node, "*")) {
        result = wrap(ua * ub);
    } else if (is_op(node, "/") || is_op(node, "%")) {
        /* / and % are unsigned in NASM; // and %% are the signed forms. */
        if (b == 0) {
            return invalid(error, "divisao por zero");
        }
        result = wrap(is_op(node, "/") ? ua / ub : ua % ub);
    } else if (is_op(node, "//") || is_op(node, "%%")) {
        if (b == 0) {
            return invalid(error, "divisao por zero");
        }
        /* Truncated toward zero, as C does; INT64_MIN // -1 wraps like the rest. */
        int64_t quotient = (b == -1) ? wrap(0 - ua) : a / b;
        result = is_op(node, "//") ? quotient : wrap(ua - (uint64_t)quotient * ub);
    } else if (is_op(node, "<<") || is_op(node, "<<<")) {
        result = wrap(shift_left(ua, b));
    } else if (is_op(node, ">>")) {
        result = b >= 64 ? 0 : wrap(ua >> b);
    } else if (is_op(node, ">>>")) {
        result = b >= 64 ? (a < 0 ? -1 : 0) : a >> b;
    } else if (is_op(node, "&")) {
        result = wrap(ua & ub);
    } else if (is_op(node, "|")) {
        result = wrap(ua | ub);
    } else if (is_op(node, "^")) {
        result = wrap(ua ^ ub);
    } else if (is_op(node, "==") || is_op(node, "=")) {
        result = a == b;
    } else if (is_op(node, "!=") || is_op(node, "<>")) {
        result = a != b;
    } else if (is_op(node, "<")) {
        result = a < b;
    } else if (is_op(node, ">")) {
        result = a > b;
    } else if (is_op(node, "<=")) {
        result = a <= b;
    } else if (is_op(node, ">=")) {
        result = a >= b;
    } else if (is_op(node, "&&")) {
        result = a != 0 && b != 0;
    } else if (is_op(node, "||")) {
        result = a != 0 || b != 0;
    } else {
        result = (a != 0) != (b != 0);              /* ^^ */
    }
    *value = nasm_value_number(result);
    return NASM_EVAL_OK;
}

/* A character constant: up to 8 bytes, the first one lowest. */
static NasmEvalResult string_value(Str bytes, NasmValue *value, Error *error) {
    if (bytes.length > 8) {
        return invalid(error, "constante de caractere com mais de 8 bytes");
    }
    uint64_t number = 0;
    for (size_t i = bytes.length; i > 0; i--) {
        number = (number << 8) | (unsigned char)bytes.data[i - 1];
    }
    *value = nasm_value_number(wrap(number));
    return NASM_EVAL_OK;
}

NasmEvalResult nasm_expr_evaluate(const NasmNode *node, const NasmScope *scope,
                                  NasmValue *value, Error *error) {
    switch (node->kind) {
    case NASM_NODE_NUMBER:
        *value = nasm_value_number(wrap(node->number));
        return NASM_EVAL_OK;
    case NASM_NODE_STRING:
        return string_value(node->text, value, error);
    case NASM_NODE_SYMBOL:
        if (scope->lookup == nullptr || !scope->lookup(scope->context, node->text, value)) {
            return unresolved(error, node->text);
        }
        return NASM_EVAL_OK;
    case NASM_NODE_HERE:
        if (scope->here == nullptr) {
            return unresolved(error, STR_LIT("$"));
        }
        *value = *scope->here;
        return NASM_EVAL_OK;
    case NASM_NODE_SECTION_BASE:
        if (scope->base == nullptr) {
            return unresolved(error, STR_LIT("$$"));
        }
        *value = *scope->base;
        return NASM_EVAL_OK;
    case NASM_NODE_FLOAT:
        return unresolved(error, STR_LIT("Flt"));
    case NASM_NODE_REGISTER:
        return unresolved(error, STR_LIT("RegRef"));
    case NASM_NODE_CONDITION: {
        NasmValue test;
        NasmEvalResult result = nasm_expr_evaluate(node->condition.test, scope, &test, error);
        if (result != NASM_EVAL_OK) {
            return result;
        }
        if (test.is_address) {
            return unresolved(error, STR_LIT("condicao relocavel"));
        }
        const NasmNode *chosen = test.number != 0 ? node->condition.if_true
                                                  : node->condition.if_false;
        return nasm_expr_evaluate(chosen, scope, value, error);
    }
    case NASM_NODE_UNARY: {
        NasmValue x;
        NasmEvalResult result = nasm_expr_evaluate(node->unary.operand, scope, &x, error);
        return result != NASM_EVAL_OK ? result : apply_unary(node, x, value, error);
    }
    case NASM_NODE_BINARY: {
        NasmValue a;
        NasmValue b;
        NasmEvalResult result = nasm_expr_evaluate(node->binary.left, scope, &a, error);
        if (result != NASM_EVAL_OK) {
            return result;
        }
        result = nasm_expr_evaluate(node->binary.right, scope, &b, error);
        if (result != NASM_EVAL_OK) {
            return result;
        }
        if (a.is_address || b.is_address) {
            return apply_on_address(node, a, b, value, error);
        }
        return apply_binary(node, a.number, b.number, value, error);
    }
    }
    return invalid(error, "no desconhecido");
}
