/*
 * timeflow/gas_text.c — see gas_text.h.
 */
#include "timeflow/gas_text.h"

#include <string.h>

#include "nasm/reserved.h"

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

static Str trim(Str text) {
    size_t begin = 0;
    size_t end = text.length;
    while (begin < end && is_space(text.data[begin])) {
        begin++;
    }
    while (end > begin && is_space(text.data[end - 1])) {
        end--;
    }
    return str_slice(text, begin, end);
}

static bool is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || c == '_' || c == '.' || c == '$' || c == '@' || c == '?';
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool equal_nocase(Str a, const char *b) {
    size_t length = strlen(b);
    if (a.length != length) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (lower(a.data[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

static bool starts_nocase(Str text, const char *prefix) {
    size_t length = strlen(prefix);
    return text.length >= length && equal_nocase(str_slice(text, 0, length), prefix);
}

/* ------------------------------------------------------------------ lines */

GasLine gas_read_line(Str text) {
    if (text.length > 0 && text.data[text.length - 1] == '\r') {
        text.length--;
    }
    GasLine line = { .kind = GAS_LINE_BLANK, .text = text };
    Str body = trim(text);
    if (body.length == 0) {
        return line;
    }
    if (body.data[0] == '#' || body.data[0] == '/') {
        line.kind = GAS_LINE_COMMENT;
        return line;
    }
    if (!is_space(text.data[0]) && body.data[body.length - 1] == ':') {
        line.kind = GAS_LINE_LABEL;
        line.name = gas_unquote(trim(str_slice(body, 0, body.length - 1)));
        return line;
    }
    if (body.data[0] == '.') {
        size_t end = 0;
        while (end < body.length && !is_space(body.data[end])) {
            end++;
        }
        line.kind = GAS_LINE_DIRECTIVE;
        line.name = str_slice(body, 0, end);
        line.args = trim(str_slice(body, end, body.length));
        return line;
    }
    line.kind = GAS_LINE_INSTRUCTION;
    return line;
}

Vec gas_split(Arena *arena, Str text) {
    Vec parts;
    vec_init(&parts, arena, sizeof(Str));
    text = trim(text);
    if (text.length == 0) {
        return parts;
    }
    int depth = 0;
    bool quoted = false;
    size_t start = 0;
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        if (quoted) {
            if (c == '\\' && i + 1 < text.length) {
                i++;
            } else if (c == '"') {
                quoted = false;
            }
            continue;
        }
        if (c == '"') {
            quoted = true;
        } else if (c == '[' || c == '(') {
            depth++;
        } else if ((c == ']' || c == ')') && depth > 0) {
            depth--;
        } else if (c == ',' && depth == 0) {
            *(Str *)vec_push(&parts) = trim(str_slice(text, start, i));
            start = i + 1;
        }
    }
    *(Str *)vec_push(&parts) = trim(str_slice(text, start, text.length));
    return parts;
}

Str gas_unquote(Str text) {
    if (text.length >= 2 && text.data[0] == '"' && text.data[text.length - 1] == '"') {
        return str_slice(text, 1, text.length - 1);
    }
    return text;
}

size_t gas_string_bytes(Str args) {
    size_t bytes = 0;
    bool quoted = false;
    for (size_t i = 0; i < args.length; i++) {
        char c = args.data[i];
        if (!quoted) {
            quoted = c == '"';
            continue;
        }
        if (c == '"') {
            quoted = false;
            continue;
        }
        if (c == '\\' && i + 1 < args.length) {
            char next = args.data[++i];
            if (next >= '0' && next <= '7') {
                for (int k = 0; k < 2 && i + 1 < args.length && args.data[i + 1] >= '0'
                                && args.data[i + 1] <= '7'; k++) {
                    i++;
                }
            } else if (next == 'x') {
                while (i + 1 < args.length && ((args.data[i + 1] >= '0' && args.data[i + 1] <= '9')
                                               || (lower(args.data[i + 1]) >= 'a'
                                                   && lower(args.data[i + 1]) <= 'f'))) {
                    i++;
                }
            }
        }
        bytes++;
    }
    return bytes;
}

/* ------------------------------------------------------------------ names */

Str gas_nasm_name(Arena *arena, Str name) {
    bool was_quoted = name.length >= 2 && name.data[0] == '"';
    name = gas_unquote(name);
    if (name.length > 0 && name.data[0] == '.') {
        return str_format(arena, "..@%.*s", (int)(name.length - 1), name.data + 1);
    }
    if (was_quoted && nasm_is_reserved(name)) {
        return str_format(arena, "$%.*s", STR_PRINT(name));
    }
    return name;
}

/* The names in an operand or expression rewritten for NASM (numbers, registers and
   operators stay as they are). */
static void put_names(Arena *arena, StrBuilder *out, Str text) {
    for (size_t i = 0; i < text.length;) {
        char c = text.data[i];
        if (c == '"') {
            size_t end = i + 1;
            while (end < text.length && text.data[end] != '"') {
                end++;
            }
            end = end < text.length ? end + 1 : end;
            str_builder_append(out, gas_nasm_name(arena, str_slice(text, i, end)));
            i = end;
            continue;
        }
        bool starts_name = c == '.' || c == '_' || c == '$' || c == '@'
                           || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        bool after_name_char = i > 0 && is_name_char(text.data[i - 1]);
        if (starts_name && !after_name_char) {
            size_t end = i;
            while (end < text.length && is_name_char(text.data[end])) {
                end++;
            }
            Str word = str_slice(text, i, end);
            if (word.data[0] == '.') {
                str_builder_append(out, gas_nasm_name(arena, word));
            } else if (equal_nocase(word, "st") && end < text.length && text.data[end] == '(') {
                /* st(1) -> st1 */
                size_t close = end;
                while (close < text.length && text.data[close] != ')') {
                    close++;
                }
                str_builder_append(out, STR_LIT("st"));
                str_builder_append(out, trim(str_slice(text, end + 1, close)));
                end = close < text.length ? close + 1 : close;
            } else if (equal_nocase(word, "st")) {
                str_builder_append(out, STR_LIT("st0"));
            } else {
                str_builder_append(out, word);
            }
            i = end;
            continue;
        }
        str_builder_append_char(out, c);
        i++;
    }
}

static Str names_of(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    put_names(arena, &out, text);
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ operands */

typedef struct {
    const char *gas;
    const char *nasm;           /* nullptr: no NASM keyword (the size is dropped) */
} SizeWord;

static const SizeWord SIZE_WORDS[] = {
    { "BYTE", "byte" }, { "WORD", "word" }, { "DWORD", "dword" }, { "QWORD", "qword" },
    { "TBYTE", "tword" }, { "XMMWORD", "oword" }, { "OWORD", "oword" }, { "YMMWORD", "yword" },
    { "ZMMWORD", "zword" }, { "MMWORD", "qword" }, { "FWORD", nullptr },
};

/* Splits "DWORD PTR rest": the size word's index (-1: none) and the rest. */
static int split_size(Str operand, Str *rest) {
    *rest = operand;
    for (size_t i = 0; i < sizeof SIZE_WORDS / sizeof SIZE_WORDS[0]; i++) {
        size_t length = strlen(SIZE_WORDS[i].gas);
        if (operand.length > length && starts_nocase(operand, SIZE_WORDS[i].gas)
            && is_space(operand.data[length])) {
            Str after = trim(str_slice(operand, length, operand.length));
            bool ends_word = after.length == 3 || !is_name_char(after.data[3]);
            if (starts_nocase(after, "PTR") && ends_word) {
                *rest = trim(str_slice(after, 3, after.length));
                return (int)i;
            }
        }
    }
    return -1;
}

static bool segment_prefix(Str text) {
    static const char *const SEGMENTS[] = { "cs:", "ds:", "es:", "fs:", "gs:", "ss:" };
    for (size_t i = 0; i < 6; i++) {
        if (starts_nocase(text, SEGMENTS[i])) {
            return true;
        }
    }
    return false;
}

/* Removes the register `rip` from an address expression ("rip+8" -> "+8"). */
static Str without_rip(Arena *arena, Str inner) {
    size_t at;
    if (!str_find(inner, STR_LIT("rip"), &at)) {
        return inner;
    }
    Str before = trim(str_slice(inner, 0, at));
    Str after = trim(str_slice(inner, at + 3, inner.length));
    if (before.length > 0 && before.data[before.length - 1] == '+') {
        before = trim(str_slice(before, 0, before.length - 1));
    }
    return str_format(arena, "%.*s%.*s", STR_PRINT(before), STR_PRINT(after));
}

static Str translate_operand(Arena *arena, Str operand) {
    operand = trim(operand);
    /* call [QWORD PTR __imp_f[rip]]: the brackets around a sized operand add nothing */
    if (operand.length > 2 && operand.data[0] == '[' && operand.data[operand.length - 1] == ']') {
        Str inside = trim(str_slice(operand, 1, operand.length - 1));
        Str ignored;
        if (split_size(inside, &ignored) >= 0) {
            operand = inside;
        }
    }
    Str rest;
    int size = split_size(operand, &rest);
    if (starts_nocase(rest, "OFFSET FLAT:")) {
        return names_of(arena, trim(str_slice(rest, 12, rest.length)));
    }
    if (starts_nocase(rest, "OFFSET ")) {
        return names_of(arena, trim(str_slice(rest, 7, rest.length)));
    }
    size_t open;
    bool has_bracket = str_find(rest, STR_LIT("["), &open);
    if (!has_bracket && size < 0 && !segment_prefix(rest)) {
        return names_of(arena, rest);
    }
    Str segment = { 0 };
    if (segment_prefix(rest)) {
        segment = str_slice(rest, 0, 3);
        rest = trim(str_slice(rest, 3, rest.length));
        has_bracket = str_find(rest, STR_LIT("["), &open);
    }
    Str displacement = rest;
    Str inner = { 0 };
    if (has_bracket) {
        size_t close = rest.length;
        while (close > open && rest.data[close - 1] != ']') {
            close--;
        }
        displacement = trim(str_slice(rest, 0, open));
        inner = trim(str_slice(rest, open + 1, close > open ? close - 1 : open + 1));
    }
    displacement = names_of(arena, displacement);
    inner = names_of(arena, inner);
    StrBuilder out;
    str_builder_init(&out, arena);
    if (size >= 0 && SIZE_WORDS[size].nasm != nullptr) {
        str_builder_append_format(&out, "%s ", SIZE_WORDS[size].nasm);
    }
    str_builder_append_char(&out, '[');
    if (segment.length > 0) {
        str_builder_append(&out, segment);
    }
    size_t rip;
    if (str_find(inner, STR_LIT("rip"), &rip)) {
        Str offset = without_rip(arena, inner);
        str_builder_append(&out, STR_LIT("rel "));
        str_builder_append(&out, displacement.length > 0 ? displacement : STR_LIT("0"));
        if (offset.length > 0) {
            if (offset.data[0] != '+' && offset.data[0] != '-') {
                str_builder_append_char(&out, '+');
            }
            str_builder_append(&out, offset);
        }
    } else if (inner.length == 0) {
        str_builder_append(&out, displacement);
    } else {
        str_builder_append(&out, inner);
        bool is_zero = displacement.length == 0 || str_equal(displacement, STR_LIT("0"));
        if (!is_zero) {
            if (displacement.data[0] != '-') {
                str_builder_append_char(&out, '+');
            }
            str_builder_append(&out, displacement);
        }
    }
    str_builder_append_char(&out, ']');
    return str_builder_result(&out);
}

Str gas_address(Str operand) {
    Str rest;
    split_size(trim(operand), &rest);
    return rest;
}

/* ------------------------------------------------------------------ instructions */

static bool is_prefix(Str word) {
    static const char *const PREFIXES[] = {
        "rep", "repe", "repz", "repne", "repnz", "lock", "notrack", "data16", "addr32",
        "rex64", nullptr,
    };
    for (size_t i = 0; PREFIXES[i] != nullptr; i++) {
        if (equal_nocase(word, PREFIXES[i])) {
            return true;
        }
    }
    return false;
}

/* stos, movs, lods, scas, cmps, ins, outs with or without the size letter. */
static bool is_string_word(Str word) {
    static const char *const STRINGS[] = { "stos", "movs", "lods", "scas", "cmps", "ins",
                                           "outs", nullptr };
    for (size_t i = 0; STRINGS[i] != nullptr; i++) {
        size_t length = strlen(STRINGS[i]);
        if (!starts_nocase(word, STRINGS[i])) {
            continue;
        }
        if (word.length == length) {
            return true;
        }
        char last = lower(word.data[length]);
        if (word.length == length + 1 && (last == 'b' || last == 'w' || last == 'd'
                                          || last == 'q')) {
            return true;
        }
    }
    return false;
}

static Str next_word(Str *text) {
    Str rest = trim(*text);
    size_t end = 0;
    while (end < rest.length && !is_space(rest.data[end])) {
        end++;
    }
    *text = trim(str_slice(rest, end, rest.length));
    return str_slice(rest, 0, end);
}

GasInstruction gas_translate(Arena *arena, Str text, bool for_analysis) {
    GasInstruction result;
    StrBuilder out;
    str_builder_init(&out, arena);
    Str rest = trim(text);
    Str word = next_word(&rest);
    while (is_prefix(word) && rest.length > 0) {
        str_builder_append(&out, str_lower(arena, word));
        str_builder_append_char(&out, ' ');
        word = next_word(&rest);
    }
    result.operands = gas_split(arena, rest);
    Str mnemonic = str_lower(arena, word);
    if (str_equal(mnemonic, STR_LIT("movabs"))) {
        mnemonic = STR_LIT("mov");
    }
    if (is_string_word(mnemonic)) {
        bool has_xmm = false;
        bool has_segment = false;
        int size = -1;
        for (size_t i = 0; i < result.operands.count; i++) {
            Str operand = *(Str *)vec_at(&result.operands, i);
            size_t at;
            has_xmm = has_xmm || str_find(str_lower(arena, operand), STR_LIT("xmm"), &at);
            Str address;
            int found = split_size(operand, &address);
            size = size < 0 ? found : size;
            has_segment = has_segment || segment_prefix(address);
        }
        if (!has_xmm && (result.operands.count == 0 || has_segment)) {
            /* the implicit operands written out: NASM writes only the mnemonic */
            static const char LETTERS[] = { 'b', 'w', 'd', 'q' };
            bool has_letter = mnemonic.length == 5 || (mnemonic.length == 4
                                                       && str_starts_with(mnemonic,
                                                                          STR_LIT("ins")));
            str_builder_append(&out, mnemonic);
            if (!has_letter && size >= 0 && size <= 3) {
                str_builder_append_char(&out, LETTERS[size]);
            }
            vec_init(&result.operands, arena, sizeof(Str));
            result.nasm = str_builder_result(&out);
            return result;
        }
    }
    if (for_analysis && str_equal(mnemonic, STR_LIT("mov")) && result.operands.count == 2) {
        Str source = *(Str *)vec_at(&result.operands, 1);
        Str address;
        size_t at;
        split_size(source, &address);
        if (str_starts_with(address, STR_LIT(".refptr."))
            && str_find(address, STR_LIT("[rip]"), &at)) {
            Str name = str_slice(address, 8, at);
            str_builder_append_format(&out, "lea %.*s, [rel %.*s]",
                                      STR_PRINT(*(Str *)vec_at(&result.operands, 0)),
                                      STR_PRINT(gas_nasm_name(arena, name)));
            result.nasm = str_builder_result(&out);
            return result;
        }
    }
    str_builder_append(&out, mnemonic);
    for (size_t i = 0; i < result.operands.count; i++) {
        str_builder_append(&out, i == 0 ? STR_LIT(" ") : STR_LIT(", "));
        str_builder_append(&out, translate_operand(arena, *(Str *)vec_at(&result.operands, i)));
    }
    result.nasm = str_builder_result(&out);
    return result;
}
