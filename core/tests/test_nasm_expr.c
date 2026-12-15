/*
 * tests/test_nasm_expr.c — numbers, reading expressions into trees, and computing them.
 * tests/test_core_nasm.py compares many more expressions with the Python reader.
 */
#include <string.h>

#include "nasm/eval.h"
#include "nasm/expr.h"
#include "tests/check.h"

static uint64_t number(const char *token) {
    uint64_t value = 0xDEAD;
    Error error;
    CHECK(nasm_parse_number(str_from_cstr(token), &value, &error));
    return value;
}

static void test_numbers(void) {
    CHECK(number("0x1F") == 31);
    CHECK(number("1Fh") == 31);
    CHECK(number("0B800h") == 0xB800);
    CHECK(number("$1F") == 31);
    CHECK(number("0b101") == 5);
    CHECK(number("101b") == 5);
    CHECK(number("17q") == 15);
    CHECK(number("0d10") == 10);
    CHECK(number("1_000") == 1000);
    uint64_t value;
    Error error;
    CHECK(!nasm_parse_number(STR_LIT("12z"), &value, &error));
    CHECK_STR(str_from_cstr(error.message), STR_LIT("numero invalido: '12z'"));
    CHECK(nasm_is_float_literal(STR_LIT("1.5e3")));
    CHECK(nasm_is_float_literal(STR_LIT(" -0x1.8p3")));
    CHECK(nasm_is_float_literal(STR_LIT("__Infinity__")));
    CHECK(!nasm_is_float_literal(STR_LIT("15")));
}

/* Reads `text` (registers on, parent label "main") and writes the tree back as text. */
static Str round_trip(Arena *arena, const char *text) {
    NasmExpr expr;
    Error error;
    NasmNames names = { .local_parent = STR_LIT("main"), .registers = true };
    if (!nasm_expr_parse(arena, str_from_cstr(text), names, &expr, &error)) {
        return str_format(arena, "error: %s", error.message);
    }
    return nasm_node_text(arena, expr.root);
}

static void test_parse(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    CHECK_STR(round_trip(&arena, "a + b * 2"), STR_LIT("a + (b * 2)"));
    CHECK_STR(round_trip(&arena, "(a + b) * 2"), STR_LIT("(a + b) * 2"));
    CHECK_STR(round_trip(&arena, "-.loop"), STR_LIT("-main.loop"));
    CHECK_STR(round_trip(&arena, "rbx + rcx*8 + 16"), STR_LIT("(rbx + (rcx * 8)) + 16"));
    CHECK_STR(round_trip(&arena, "$rbx"), STR_LIT("rbx"));
    CHECK_STR(round_trip(&arena, "x ? 1 : 2"), STR_LIT("x ? 1 : 2"));
    CHECK_STR(round_trip(&arena, "a == 1 | 2"), STR_LIT("a == (1 | 2)"));
    CHECK_STR(round_trip(&arena, "__float32__(1.5)"), STR_LIT("__float32__(1.5)"));
    CHECK_STR(round_trip(&arena, "seg x"), STR_LIT("seg(x)"));
    CHECK_STR(round_trip(&arena, "'ab'"), STR_LIT("b'ab'"));
    CHECK_STR(round_trip(&arena, "$ - $$"), STR_LIT("$ - $$"));
    CHECK_STR(round_trip(&arena, "  "), STR_LIT("error: expressao vazia"));
    CHECK_STR(round_trip(&arena, "a +"), STR_LIT("error: fim inesperado em 'a +'"));
    CHECK_STR(round_trip(&arena, "(a"), STR_LIT("error: fim inesperado em '(a'"));
    CHECK_STR(round_trip(&arena, "a b"), STR_LIT("error: sobra 'b' em 'a b'"));
    CHECK_STR(round_trip(&arena, "a # b"), STR_LIT("error: caractere inesperado '#' em 'a # b'"));
    CHECK_STR(round_trip(&arena, "x ? 1"), STR_LIT("error: fim inesperado em 'x ? 1'"));

    NasmExpr expr;
    Error error;
    CHECK(nasm_expr_parse(&arena, STR_LIT("a + b - a"), (NasmNames){ 0 }, &expr, &error));
    Vec symbols = nasm_node_symbols(&arena, expr.root);
    CHECK(symbols.count == 3);
    CHECK_STR(*(Str *)vec_at(&symbols, 2), STR_LIT("a"));
    CHECK(!nasm_node_has_register(expr.root));
    arena_free(&arena);
}

/* Symbols for the evaluation tests: `msg` and `msg_end` in .data, `size` a constant. */
static bool lookup(void *context, Str name, NasmValue *value) {
    (void)context;
    if (str_equal(name, STR_LIT("msg"))) {
        *value = nasm_value_address(STR_LIT(".data"), 4);
    } else if (str_equal(name, STR_LIT("msg_end"))) {
        *value = nasm_value_address(STR_LIT(".data"), 20);
    } else if (str_equal(name, STR_LIT("size"))) {
        *value = nasm_value_number(10);
    } else {
        return false;
    }
    return true;
}

static NasmEvalResult evaluate(Arena *arena, const char *text, NasmValue *value, Error *error) {
    NasmExpr expr;
    CHECK(nasm_expr_parse(arena, str_from_cstr(text), (NasmNames){ 0 }, &expr, error));
    NasmValue here = nasm_value_address(STR_LIT(".data"), 30);
    NasmEvalContext context = { .lookup = lookup, .here = &here };
    return nasm_expr_evaluate(expr.root, &context, value, error);
}

static int64_t evaluate_number(Arena *arena, const char *text) {
    NasmValue value = { 0 };
    Error error;
    CHECK(evaluate(arena, text, &value, &error) == NASM_EVAL_OK && !value.is_address);
    return value.number;
}

static void test_evaluate(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    CHECK(evaluate_number(&arena, "msg_end - msg") == 16);
    CHECK(evaluate_number(&arena, "$ - msg") == 26);
    CHECK(evaluate_number(&arena, "size * 3 + 1") == 31);
    CHECK(evaluate_number(&arena, "-1 / 2") == INT64_MAX);       /* / is unsigned */
    CHECK(evaluate_number(&arena, "-7 // 2") == -3);
    CHECK(evaluate_number(&arena, "-7 %% 2") == -1);
    CHECK(evaluate_number(&arena, "-1 >> 60") == 15);
    CHECK(evaluate_number(&arena, "-16 >>> 2") == -4);
    CHECK(evaluate_number(&arena, "1 << 64") == 0);
    CHECK(evaluate_number(&arena, "-1 < 0") == 1);
    CHECK(evaluate_number(&arena, "'AB'") == 0x4241);
    CHECK(evaluate_number(&arena, "size > 5 ? 7 : 8") == 7);

    NasmValue value;
    Error error;
    CHECK(evaluate(&arena, "msg + 2", &value, &error) == NASM_EVAL_OK);
    CHECK(value.is_address && value.number == 6);
    CHECK_STR(value.section, STR_LIT(".data"));
    CHECK(evaluate(&arena, "missing + 1", &value, &error) == NASM_EVAL_UNRESOLVED);
    CHECK_STR(str_from_cstr(error.message), STR_LIT("missing"));
    CHECK(evaluate(&arena, "msg * 2", &value, &error) == NASM_EVAL_UNRESOLVED);
    CHECK(evaluate(&arena, "1.5", &value, &error) == NASM_EVAL_UNRESOLVED);
    CHECK(evaluate(&arena, "1 / 0", &value, &error) == NASM_EVAL_INVALID);
    CHECK_STR(str_from_cstr(error.message), STR_LIT("divisao por zero"));
    CHECK(evaluate(&arena, "'123456789'", &value, &error) == NASM_EVAL_INVALID);
    arena_free(&arena);
}

int main(void) {
    test_numbers();
    test_parse();
    test_evaluate();
    return check_exit_code();
}
