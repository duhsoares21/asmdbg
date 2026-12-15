/*
 * nasm/directives.c — scanning %if, %define, %macro and %include in the sources.
 * See directives.h.
 *
 * The scan follows NASM's own order: a file is read top to bottom and an %include is
 * scanned where it appears, so defines made by an included file are visible after it.
 * The %if blocks of each file are a stack; every branch records whether it is active,
 * which needs three values, because a condition the scan cannot evaluate makes its
 * branch, and every later branch of the same block, unknown.
 */
#include "nasm/directives.h"

#include <stdio.h>
#include <string.h>

#include "base/file.h"
#include "nasm/eval.h"
#include "nasm/expr.h"
#include "nasm/text.h"

/* ------------------------------------------------------------------ paths */

static char fold_path_char(char c) {
    if (c == '/') {
        return '\\';
    }
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

bool nasm_same_file(Str a, Str b) {
    if (a.length != b.length) {
        return false;
    }
    for (size_t i = 0; i < a.length; i++) {
        if (fold_path_char(a.data[i]) != fold_path_char(b.data[i])) {
            return false;
        }
    }
    return true;
}

static Str macro_line_key(Arena *arena, Str file, int line) {
    Str key = str_format(arena, "%d:%.*s", line, STR_PRINT(file));
    char *folded = (char *)key.data;
    for (size_t i = 0; i < key.length; i++) {
        folded[i] = fold_path_char(folded[i]);
    }
    return key;
}

const NasmMacro *nasm_macro_at(const NasmDirectiveScan *scan, NasmPosition position) {
    char buffer[1024];
    int length = snprintf(buffer, sizeof buffer, "%d:%.*s", position.line,
                          STR_PRINT(position.file));
    if (length < 0 || (size_t)length >= sizeof buffer) {
        return nullptr;
    }
    for (int i = 0; i < length; i++) {
        buffer[i] = fold_path_char(buffer[i]);
    }
    return map_get(&scan->macro_lines, (Str){ buffer, (size_t)length });
}

/* ------------------------------------------------------------------ the scanner */

/* A single-line macro: its body as text. A macro with parameters, or an %assign whose value
   the scan could not compute, has a body that is a single '\0': it is defined, but no
   expression made with it can be evaluated. */
typedef struct {
    Str body;
    bool is_defined;            /* false after %undef */
} Define;

/* An open %if block: its current branch, whether an earlier branch was already taken,
   and whether the code around the block is active. */
typedef struct {
    int parent;
    NasmMaybe parent_active;
    int branch;
    NasmMaybe taken;
} OpenCondition;

typedef struct {
    Arena *arena;
    const NasmUnit *unit;
    Vec include_prefixes;       /* Str */
    NasmDirectiveScan *out;
    Map defines;                /* name -> Define */
    Map macros;                 /* %macro names, case-sensitive */
    Map imacros;                /* %imacro names, in lower case */
    Error *error;
} Scanner;

static bool is_defined(const Scanner *scanner, Str name) {
    const Define *define = map_get(&scanner->defines, name);
    return define != nullptr && define->is_defined;
}

static void set_define(Scanner *scanner, Str name, Str body) {
    Define *define = map_get(&scanner->defines, name);
    if (define == nullptr) {
        define = arena_alloc(scanner->arena, sizeof *define);
        map_put(&scanner->defines, name, define);
    }
    define->body = body;
    define->is_defined = true;
}

static const Str NOT_EVALUABLE = { "\0", 1 };

static bool is_macro_name(const Scanner *scanner, Str word) {
    return map_get(&scanner->macros, word) != nullptr
           || map_get(&scanner->imacros, nasm_lower(scanner->arena, word)) != nullptr;
}

/* Characters that can start a name in macro expansion and in macro calls. */
static bool is_identifier_start(char c) {
    return nasm_is_name_start(c) || c == '?' || c == '$';
}

static size_t identifier_end(Str text, size_t start) {
    size_t end = start + 1;
    while (end < text.length && nasm_is_name_char(text.data[end])) {
        end += 1;
    }
    return end;
}

/* Replaces every defined name in `text` with its body, expanded again, up to 16 levels.
   Like a regular expression search, names are found anywhere, even after a digit. */
static Str expand(Scanner *scanner, Str text, int depth) {
    if (depth > 16) {
        return text;
    }
    StrBuilder out;
    str_builder_init(&out, scanner->arena);
    size_t at = 0;
    while (at < text.length) {
        if (!is_identifier_start(text.data[at])) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        size_t end = identifier_end(text, at);
        Str name = str_slice(text, at, end);
        const Define *define = map_get(&scanner->defines, name);
        str_builder_append(&out, define != nullptr && define->is_defined
                                     ? expand(scanner, define->body, depth + 1) : name);
        at = end;
    }
    return str_builder_result(&out);
}

/* The integer value of an %if expression once macros are expanded; false when it has
   none (a symbol, a float, an error). */
static bool evaluate_condition_expression(Scanner *scanner, Str text, int64_t *value) {
    NasmExpr expr;
    Error ignored;
    if (!nasm_expr_parse(scanner->arena, expand(scanner, text, 0), (NasmNames){ 0 }, &expr,
                         &ignored)) {
        return false;
    }
    NasmEvalContext context = { 0 };
    NasmValue result;
    if (nasm_expr_evaluate(expr.root, &context, &result, &ignored) != NASM_EVAL_OK
        || result.is_address) {
        return false;
    }
    *value = result.number;
    return true;
}

/* The first whitespace-separated word of `text`; empty when there is none. */
static Str first_word(Str text, Str *rest) {
    text = nasm_trim(text);
    size_t end = 0;
    while (end < text.length && !nasm_is_space(text.data[end])) {
        end += 1;
    }
    if (rest != nullptr) {
        *rest = nasm_trim(str_slice(text, end, text.length));
    }
    return str_slice(text, 0, end);
}

/* The two sides of an %ifidn, expanded, without spaces. */
static Str identity_side(Scanner *scanner, Str side) {
    Str expanded = nasm_trim(expand(scanner, side, 0));
    char *packed = arena_alloc(scanner->arena, expanded.length + 1);
    size_t length = 0;
    for (size_t i = 0; i < expanded.length; i++) {
        if (expanded.data[i] != ' ') {
            packed[length++] = expanded.data[i];
        }
    }
    return (Str){ packed, length };
}

static NasmMaybe maybe(bool value) {
    return value ? NASM_YES : NASM_NO;
}

/* The value of the condition of an %if-family directive (`name` starts with "if"). */
static NasmMaybe evaluate_condition(Scanner *scanner, Str name, Str args) {
    bool is_negated = str_starts_with(name, STR_LIT("ifn"));
    Str kind = str_slice(name, 2, name.length);
    if (str_starts_with(kind, STR_LIT("n"))) {
        kind = str_slice(kind, 1, kind.length);
    }
    NasmMaybe value;
    if (str_equal(kind, STR_LIT("def"))) {
        Str word = first_word(args, nullptr);
        if (word.length == 0) {
            return NASM_UNKNOWN;
        }
        value = maybe(is_defined(scanner, word));
    } else if (str_equal(kind, STR_LIT("idn")) || str_equal(kind, STR_LIT("idni"))) {
        size_t comma;
        if (!str_find(args, STR_LIT(","), &comma)) {
            return NASM_UNKNOWN;
        }
        Str a = identity_side(scanner, str_slice(args, 0, comma));
        Str b = identity_side(scanner, str_slice(args, comma + 1, args.length));
        value = maybe(str_equal(kind, STR_LIT("idni")) ? nasm_equal_ignoring_case(a, b)
                                                       : str_equal(a, b));
    } else if (str_equal(kind, STR_LIT("macro"))) {
        Str word = first_word(args, nullptr);
        if (word.length == 0) {
            return NASM_UNKNOWN;
        }
        value = maybe(is_macro_name(scanner, word));
    } else if (kind.length == 0) {
        int64_t number;
        if (!evaluate_condition_expression(scanner, args, &number)) {
            return NASM_UNKNOWN;
        }
        value = maybe(number != 0);
    } else {
        return NASM_UNKNOWN;
    }
    if (is_negated) {
        return value == NASM_YES ? NASM_NO : NASM_YES;
    }
    return value;
}

/* ------------------------------------------------------------------ includes */

/* The file name of an %include: "x", 'x', <x> or a bare word. */
static Str include_name(Str args) {
    Str text = args;
    size_t at = 0;
    while (at < text.length && nasm_is_space(text.data[at])) {
        at += 1;
    }
    if (at == text.length) {
        return (Str){ 0 };
    }
    char open = text.data[at];
    char close = open == '<' ? '>' : open;
    if (open == '"' || open == '\'' || open == '<') {
        for (size_t end = at + 1; end < text.length; end++) {
            if (text.data[end] == close) {
                return str_slice(text, at + 1, end);
            }
        }
    }
    size_t end = at;
    while (end < text.length && !nasm_is_space(text.data[end])) {
        end += 1;
    }
    return str_slice(text, at, end);
}

/* Where NASM finds an included file: the current folder (the unit's cwd), then each -I
   prefix glued to the name. Empty when it is in none of them. */
static Str resolve_include(Scanner *scanner, Str args) {
    Str name = include_name(args);
    if (name.data == nullptr) {
        return (Str){ 0 };
    }
    Vec candidates;
    vec_init(&candidates, scanner->arena, sizeof(Str));
    if (file_is_absolute(name)) {
        *(Str *)vec_push(&candidates) = name;
    } else {
        *(Str *)vec_push(&candidates) = file_join(scanner->arena, scanner->unit->cwd, name);
        for (size_t i = 0; i < scanner->include_prefixes.count; i++) {
            Str prefix = *(Str *)vec_at(&scanner->include_prefixes, i);
            Str glued = str_format(scanner->arena, "%.*s%.*s", STR_PRINT(prefix), STR_PRINT(name));
            *(Str *)vec_push(&candidates) = file_join(scanner->arena, scanner->unit->cwd, glued);
        }
    }
    for (size_t i = 0; i < candidates.count; i++) {
        Str candidate = *(Str *)vec_at(&candidates, i);
        if (file_exists(candidate)) {
            return file_full_path(scanner->arena, candidate);
        }
    }
    return (Str){ 0 };
}

/* ------------------------------------------------------------------ lines */

/* A directive line: '%', the name, and the rest. */
static bool split_directive(Str code, Str *name, Str *args) {
    size_t at = 0;
    while (at < code.length && nasm_is_space(code.data[at])) {
        at += 1;
    }
    if (at == code.length || code.data[at] != '%') {
        return false;
    }
    at += 1;
    while (at < code.length && nasm_is_space(code.data[at])) {
        at += 1;
    }
    char c = at < code.length ? code.data[at] : '\0';
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')) {
        return false;
    }
    size_t start = at;
    while (at < code.length && (nasm_is_name_char(code.data[at]) && !strchr(".?$@#~", code.data[at]))) {
        at += 1;
    }
    *name = str_slice(code, start, at);
    *args = nasm_trim(str_slice(code, at, code.length));
    return true;
}

/* The word a line starts with, after an optional "label:", which may be a macro call. */
static Str called_word(Str code) {
    size_t at = 0;
    while (at < code.length && nasm_is_space(code.data[at])) {
        at += 1;
    }
    if (at == code.length || !is_identifier_start(code.data[at])) {
        return (Str){ 0 };
    }
    size_t first_end = identifier_end(code, at);
    Str first = str_slice(code, at, first_end);
    if (first_end < code.length && code.data[first_end] == ':') {
        size_t next = first_end + 1;
        while (next < code.length && nasm_is_space(code.data[next])) {
            next += 1;
        }
        if (next < code.length && is_identifier_start(code.data[next])) {
            return str_slice(code, next, identifier_end(code, next));
        }
    }
    return first;
}

static bool matches_family(Str name, const char *const *prefixes, size_t prefix_count) {
    static const char *const kinds[] = { "", "def", "idn", "idni", "macro", "ctx", "id", "num",
                                         "str", "token", "empty", "env", "usable", "using" };
    for (size_t p = 0; p < prefix_count; p++) {
        Str prefix = str_from_cstr(prefixes[p]);
        if (!str_starts_with(name, prefix)) {
            continue;
        }
        Str kind = str_slice(name, prefix.length, name.length);
        for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
            if (str_equal(kind, str_from_cstr(kinds[k]))) {
                return true;
            }
        }
    }
    return false;
}

static bool opens_condition(Str name) {
    static const char *const prefixes[] = { "if", "ifn" };
    return matches_family(name, prefixes, 2);
}

static bool continues_condition(Str name) {
    static const char *const prefixes[] = { "elif", "elifn" };
    return matches_family(name, prefixes, 2);
}

static bool opens_macro(Str name) {
    return str_equal(name, STR_LIT("macro")) || str_equal(name, STR_LIT("imacro"))
           || str_equal(name, STR_LIT("rmacro")) || str_equal(name, STR_LIT("irmacro"));
}

static bool closes_macro(Str name) {
    return str_equal(name, STR_LIT("endmacro")) || str_equal(name, STR_LIT("endm"));
}

static bool is_single_line_define(Str name) {
    return str_equal(name, STR_LIT("define")) || str_equal(name, STR_LIT("xdefine"))
           || str_equal(name, STR_LIT("idefine")) || str_equal(name, STR_LIT("xidefine"));
}

/* ------------------------------------------------------------------ one file */

/* The state of scanning one file: its open %if blocks and %macro bodies. */
typedef struct {
    Scanner *scanner;
    Str path;
    NasmMaybe parent_active;    /* of the %include that brought this file in */
    int depth;                  /* how many %includes deep */
    Vec conditions;             /* OpenCondition */
    Vec open_macros;            /* NasmMacro */
} FileScan;

static int current_branch(const FileScan *file) {
    if (file->conditions.count == 0) {
        return -1;
    }
    return ((OpenCondition *)vec_at(&file->conditions, file->conditions.count - 1))->branch;
}

static NasmBranch *branch_at(const FileScan *file, int index) {
    return vec_at(&file->scanner->out->branches, (size_t)index);
}

static NasmMaybe current_activity(const FileScan *file) {
    if (file->conditions.count == 0) {
        return file->parent_active;
    }
    return branch_at(file, current_branch(file))->is_active;
}

/* Opens the next branch of a block whose condition for this branch is `value`. */
static void open_branch(FileScan *file, OpenCondition *condition, int line, NasmMaybe value) {
    NasmMaybe active;
    if (condition->parent_active == NASM_NO || condition->taken == NASM_YES) {
        active = NASM_NO;
    } else if (value == NASM_UNKNOWN || condition->taken == NASM_UNKNOWN
               || condition->parent_active == NASM_UNKNOWN) {
        active = value == NASM_NO ? NASM_NO : NASM_UNKNOWN;
    } else {
        active = value;
    }
    if (condition->taken != NASM_YES) {
        if (value == NASM_YES && condition->taken == NASM_NO) {
            condition->taken = NASM_YES;
        } else if (value == NASM_UNKNOWN || condition->taken == NASM_UNKNOWN) {
            condition->taken = NASM_UNKNOWN;
        }
    }
    NasmBranch *branch = vec_push(&file->scanner->out->branches);
    *branch = (NasmBranch){ .file = file->path, .start = line, .end = line,
                            .parent = condition->parent, .is_active = active };
    vec_init(&branch->content, file->scanner->arena, sizeof(int));
    condition->branch = (int)file->scanner->out->branches.count - 1;
}

static NasmDirective *add_directive(FileScan *file, Str name, Str args, int line,
                                    NasmMaybe active, int branch) {
    NasmDirective *directive = vec_push(&file->scanner->out->directives);
    *directive = (NasmDirective){ .name = name, .args = args,
                                  .position = { file->path, line },
                                  .is_active = active, .branch = branch };
    return directive;
}

/* Inside a macro body only nesting matters: the body is code for later, not for now. */
static void scan_macro_body(FileScan *file, bool is_directive, Str name, int line) {
    if (is_directive && opens_macro(name)) {
        NasmMacro *inner = vec_push(&file->open_macros);
        *inner = (NasmMacro){ .position = { file->path, line }, .end = line,
                              .is_active = NASM_UNKNOWN };
    } else if (is_directive && closes_macro(name)) {
        NasmMacro done = *(NasmMacro *)vec_at(&file->open_macros, file->open_macros.count - 1);
        file->open_macros.count -= 1;
        done.end = line;
        if (file->open_macros.count == 0 && done.name.length > 0) {
            *(NasmMacro *)vec_push(&file->scanner->out->macros) = done;
        }
    }
}

static void scan_code_line(FileScan *file, Str code, int line) {
    if (nasm_trim(code).length == 0) {
        return;
    }
    int branch = current_branch(file);
    if (branch >= 0) {
        *(int *)vec_push(&branch_at(file, branch)->content) = line;
    }
    Str word = called_word(code);
    if (current_activity(file) != NASM_NO && word.length > 0
        && is_macro_name(file->scanner, word)) {
        *(NasmPosition *)vec_push(&file->scanner->out->invocations) =
            (NasmPosition){ file->path, line };
    }
}

/* %if, %elif, %else and %endif; false when `name` is none of them. */
static bool scan_condition(FileScan *file, Str name, Str args, int line) {
    Scanner *scanner = file->scanner;
    if (opens_condition(name)) {
        OpenCondition opened = { .parent = current_branch(file),
                                 .parent_active = current_activity(file), .taken = NASM_NO };
        OpenCondition *condition = vec_push(&file->conditions);
        *condition = opened;
        add_directive(file, name, args, line, condition->parent_active, condition->parent);
        NasmMaybe value = condition->parent_active == NASM_NO
                              ? NASM_NO : evaluate_condition(scanner, name, args);
        open_branch(file, condition, line, value);
        return true;
    }
    bool is_else = str_equal(name, STR_LIT("else"));
    if (continues_condition(name) || is_else) {
        if (file->conditions.count > 0) {
            OpenCondition *condition = vec_at(&file->conditions, file->conditions.count - 1);
            branch_at(file, condition->branch)->end = line;
            add_directive(file, name, args, line, condition->parent_active, condition->parent);
            NasmMaybe value;
            if (is_else) {
                value = NASM_YES;
            } else if (condition->parent_active == NASM_NO || condition->taken == NASM_YES) {
                value = NASM_NO;
            } else {
                Str as_if = str_format(scanner->arena, "if%.*s",
                                       STR_PRINT(str_slice(name, 4, name.length)));
                value = evaluate_condition(scanner, as_if, args);
            }
            open_branch(file, condition, line, value);
        }
        return true;
    }
    if (str_equal(name, STR_LIT("endif"))) {
        if (file->conditions.count > 0) {
            OpenCondition *condition = vec_at(&file->conditions, file->conditions.count - 1);
            file->conditions.count -= 1;
            branch_at(file, condition->branch)->end = line;
            add_directive(file, name, args, line, condition->parent_active, condition->parent);
        }
        return true;
    }
    return false;
}

static void define_single_line(Scanner *scanner, Str name, Str args) {
    if (args.length == 0 || !is_identifier_start(args.data[0])) {
        return;
    }
    size_t end = identifier_end(args, 0);
    Str macro = str_slice(args, 0, end);
    bool has_params = false;
    if (end < args.length && args.data[end] == '(') {
        const char *close = memchr(args.data + end, ')', args.length - end);
        if (close != nullptr) {
            has_params = true;
            end = (size_t)(close - args.data) + 1;
        }
    }
    Str body = nasm_trim(str_slice(args, end, args.length));
    if (str_starts_with(name, STR_LIT("x"))) {
        body = expand(scanner, body, 0);
    }
    set_define(scanner, macro, has_params ? NOT_EVALUABLE : body);
}

static bool scan_file(Scanner *scanner, Str path, NasmMaybe parent_active, int depth);

/* Directives outside the %if family. Returns false only when an included file fails. */
static bool scan_other_directive(FileScan *file, Str name, Str args, int line) {
    Scanner *scanner = file->scanner;
    NasmMaybe active = current_activity(file);
    NasmDirective *directive = add_directive(file, name, args, line, active, current_branch(file));
    if (opens_macro(name)) {
        Str params;
        Str macro_name = first_word(args, &params);
        NasmMacro *macro = vec_push(&file->open_macros);
        *macro = (NasmMacro){ .name = macro_name, .params = params,
                              .position = { file->path, line }, .end = line, .is_active = active };
        if (active != NASM_NO && macro_name.length > 0) {
            if (str_starts_with(name, STR_LIT("i"))) {
                Str lower = nasm_lower(scanner->arena, macro_name);
                map_put(&scanner->imacros, lower, (void *)lower.data);
            } else {
                map_put(&scanner->macros, macro_name, (void *)macro_name.data);
            }
        }
        return true;
    }
    if (active != NASM_YES) {
        return true;
    }
    if (is_single_line_define(name)) {
        define_single_line(scanner, name, args);
    } else if (str_equal(name, STR_LIT("undef"))) {
        Define *define = map_get(&scanner->defines, first_word(args, nullptr));
        if (define != nullptr) {
            define->is_defined = false;
        }
    } else if (str_equal(name, STR_LIT("assign")) || str_equal(name, STR_LIT("iassign"))) {
        Str value_text;
        Str macro = first_word(args, &value_text);
        if (macro.length > 0 && value_text.length > 0) {
            int64_t value;
            bool known = evaluate_condition_expression(scanner, value_text, &value);
            set_define(scanner, macro, known ? str_format(scanner->arena, "%lld", (long long)value)
                                             : NOT_EVALUABLE);
        }
    } else if (str_equal(name, STR_LIT("include"))) {
        directive->target = resolve_include(scanner, args);
        if (directive->target.length == 0) {
            *(NasmMissingInclude *)vec_push(&scanner->out->missing_includes) =
                (NasmMissingInclude){ directive->position, args };
        } else if (!scan_file(scanner, directive->target, NASM_YES, file->depth + 1)) {
            return false;
        }
    }
    return true;
}

static void remember_file(Scanner *scanner, Str path) {
    for (size_t i = 0; i < scanner->out->files.count; i++) {
        if (nasm_same_file(*(Str *)vec_at(&scanner->out->files, i), path)) {
            return;
        }
    }
    *(Str *)vec_push(&scanner->out->files) = path;
}

/* Includes nested deeper than this are not followed (NASM itself stops much earlier, at
   the include that includes itself). */
constexpr int MAX_INCLUDE_DEPTH = 32;

static bool scan_file(Scanner *scanner, Str path, NasmMaybe parent_active, int depth) {
    path = file_full_path(scanner->arena, path);
    if (depth > MAX_INCLUDE_DEPTH) {
        return true;
    }
    remember_file(scanner, path);
    Str text;
    if (!file_read_all(scanner->arena, path, &text, scanner->error)) {
        return false;
    }

    FileScan file = { .scanner = scanner, .path = path, .parent_active = parent_active,
                      .depth = depth };
    vec_init(&file.conditions, scanner->arena, sizeof(OpenCondition));
    vec_init(&file.open_macros, scanner->arena, sizeof(NasmMacro));
    NasmLineReader reader;
    nasm_line_reader_init(&reader, text);
    NasmLogicalLine logical;
    while (nasm_next_logical_line(scanner->arena, &reader, &logical)) {
        Str raw_name;
        Str args;
        bool is_directive = split_directive(logical.code, &raw_name, &args);
        Str name = is_directive ? nasm_lower(scanner->arena, raw_name) : (Str){ 0 };
        int line = logical.first_line;
        if (file.open_macros.count > 0) {
            scan_macro_body(&file, is_directive, name, line);
        } else if (!is_directive) {
            scan_code_line(&file, logical.code, line);
        } else if (!scan_condition(&file, name, args, line)
                   && !scan_other_directive(&file, name, args, line)) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ the whole unit */

static void index_macro_lines(Arena *arena, NasmDirectiveScan *scan) {
    map_init(&scan->macro_lines, arena);
    for (size_t i = 0; i < scan->macros.count; i++) {
        NasmMacro *macro = vec_at(&scan->macros, i);
        for (int line = macro->position.line + 1; line < macro->end; line++) {
            map_put(&scan->macro_lines, macro_line_key(arena, macro->position.file, line), macro);
        }
    }
}

bool nasm_scan_directives(Arena *arena, const NasmUnit *unit, NasmDirectiveScan *scan,
                          Error *error) {
    *scan = (NasmDirectiveScan){ 0 };
    vec_init(&scan->directives, arena, sizeof(NasmDirective));
    vec_init(&scan->branches, arena, sizeof(NasmBranch));
    vec_init(&scan->macros, arena, sizeof(NasmMacro));
    vec_init(&scan->files, arena, sizeof(Str));
    vec_init(&scan->missing_includes, arena, sizeof(NasmMissingInclude));
    vec_init(&scan->invocations, arena, sizeof(NasmPosition));

    Scanner scanner = { .arena = arena, .unit = unit, .out = scan, .error = error,
                        .include_prefixes = nasm_unit_include_prefixes(arena, unit) };
    map_init(&scanner.defines, arena);
    map_init(&scanner.macros, arena);
    map_init(&scanner.imacros, arena);
    set_define(&scanner, STR_LIT("__OUTPUT_FORMAT__"), unit->format);
    set_define(&scanner, STR_LIT("__?OUTPUT_FORMAT?__"), unit->format);
    for (size_t i = 0; i < unit->defines.count; i++) {
        Str define = *(Str *)vec_at(&unit->defines, i);
        size_t equals;
        if (str_find(define, STR_LIT("="), &equals)) {
            set_define(&scanner, str_slice(define, 0, equals),
                       str_slice(define, equals + 1, define.length));
        } else {
            set_define(&scanner, define, STR_LIT(""));
        }
    }

    if (!scan_file(&scanner, unit->source, NASM_YES, 0)) {
        return false;
    }
    index_macro_lines(arena, scan);
    return true;
}
