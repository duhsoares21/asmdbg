/*
 * nasm/eval.c — computing expressions. See eval.h.
 */
#include "nasm/eval.h"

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

NasmEvalResult nasm_expr_evaluate(const NasmNode *node, const NasmEvalContext *context,
                                  NasmValue *value, Error *error) {
    switch (node->kind) {
    case NASM_NODE_NUMBER:
        *value = nasm_value_number(wrap(node->number));
        return NASM_EVAL_OK;
    case NASM_NODE_STRING:
        return string_value(node->text, value, error);
    case NASM_NODE_SYMBOL:
        if (context->lookup == nullptr || !context->lookup(context->context, node->text, value)) {
            return unresolved(error, node->text);
        }
        return NASM_EVAL_OK;
    case NASM_NODE_HERE:
        if (context->here == nullptr) {
            return unresolved(error, STR_LIT("$"));
        }
        *value = *context->here;
        return NASM_EVAL_OK;
    case NASM_NODE_SECTION_BASE:
        if (context->base == nullptr) {
            return unresolved(error, STR_LIT("$$"));
        }
        *value = *context->base;
        return NASM_EVAL_OK;
    case NASM_NODE_FLOAT:
        return unresolved(error, STR_LIT("Flt"));
    case NASM_NODE_REGISTER:
        return unresolved(error, STR_LIT("RegRef"));
    case NASM_NODE_CONDITION: {
        NasmValue test;
        NasmEvalResult result = nasm_expr_evaluate(node->condition.test, context, &test, error);
        if (result != NASM_EVAL_OK) {
            return result;
        }
        if (test.is_address) {
            return unresolved(error, STR_LIT("condicao relocavel"));
        }
        const NasmNode *chosen = test.number != 0 ? node->condition.if_true
                                                  : node->condition.if_false;
        return nasm_expr_evaluate(chosen, context, value, error);
    }
    case NASM_NODE_UNARY: {
        NasmValue x;
        NasmEvalResult result = nasm_expr_evaluate(node->unary.operand, context, &x, error);
        return result != NASM_EVAL_OK ? result : apply_unary(node, x, value, error);
    }
    case NASM_NODE_BINARY: {
        NasmValue a;
        NasmValue b;
        NasmEvalResult result = nasm_expr_evaluate(node->binary.left, context, &a, error);
        if (result != NASM_EVAL_OK) {
            return result;
        }
        result = nasm_expr_evaluate(node->binary.right, context, &b, error);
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
