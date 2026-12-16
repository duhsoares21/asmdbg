/*
 * gdb/c_crash.c — the C side of a crash explanation. See c_crash.h.
 */
#include "gdb/c_crash.h"

#include <stdarg.h>
#include <stdio.h>

#include "analysis/c_declarations.h"
#include "analysis/c_lexer.h"
#include "base/file.h"
#include "gdb/mi.h"
#include "gdb/variables.h"

constexpr size_t SHOWN_VALUE_LIMIT = 60;
constexpr size_t POINTER_CHECK_LIMIT = 8;

static const char *const ABORT_FUNCTIONS[] = { "abort", "raise", "_assert", "_wassert",
                                                "__assert_func", "__assert", "__assert_fail" };

[[gnu::format(gnu_printf, 3, 4)]]
static void add_line(Arena *arena, GdbExplanation *explanation, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    char buffer[2048];
    int length = vsnprintf(buffer, sizeof buffer, format, arguments);
    va_end(arguments);
    size_t size = length < 0                         ? 0
                  : (size_t)length < sizeof buffer ? (size_t)length
                                                   : sizeof buffer - 1;
    *(Str *)vec_push(&explanation->lines) = str_copy(arena, (Str){ buffer, size });
}

static bool is_c_source(Arena *arena, Str path) {
    Str lower = str_lower(arena, path);
    return str_ends_with(lower, STR_LIT(".c")) || str_ends_with(lower, STR_LIT(".h"));
}

/* A C frame of the program: a line gdb knows in a .c/.h of the project (any file that exists
   when there is no project). */
static bool is_project_c_frame(GdbSession *session, Arena *arena, const GdbFrame *frame) {
    if (!frame->is_from_gdb || frame->line <= 0 || !is_c_source(arena, frame->file)) {
        return false;
    }
    if (session->project == nullptr) {
        return file_exists(frame->file);
    }
    Str root = str_lower(arena, file_full_path(arena, session->project->root));
    Str file = str_lower(arena, file_full_path(arena, frame->file));
    return str_starts_with(file, root);
}

static Str source_line(Arena *arena, Str path, int number) {
    Str text;
    Error error;
    if (!file_read_all(arena, path, &text, &error)) {
        return (Str){ 0 };
    }
    size_t start = 0;
    for (int line = 1; line < number && start < text.length; start++) {
        line += text.data[start] == '\n';
    }
    size_t end = start;
    while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
        end += 1;
    }
    return str_trim(str_slice(text, start, end));
}

static Str shorten(Arena *arena, Str value) {
    if (value.length <= SHOWN_VALUE_LIMIT) {
        return value;
    }
    size_t end = SHOWN_VALUE_LIMIT;
    while (end > 0 && ((unsigned char)value.data[end] & 0xC0) == 0x80) {
        end -= 1;
    }
    return str_format(arena, "%.*s...", (int)end, value.data);
}

/* The address gdb shows for a pointer: "0x0", "(Ball *) 0x0", "0x4050 <ball>"; false for
   anything else (numbers, structs). */
static bool pointer_value(Str text, uint64_t *address) {
    Str rest = str_trim(text);
    if (rest.length > 0 && rest.data[0] == '(') {
        size_t close = 0;
        while (close < rest.length && rest.data[close] != ')') {
            close += 1;
        }
        size_t after = close < rest.length ? close + 1 : rest.length;
        rest = str_trim(str_slice(rest, after, rest.length));
    }
    return str_starts_with(rest, STR_LIT("0x")) && mi_number(rest, address);
}

/* ------------------------------------------------------------------ the line's expressions */

typedef struct {
    Str expression;             /* the C text of what is dereferenced */
    Str how;                    /* "->", "[", "*" or "" (passed as it is) */
} LinePointer;

static bool is_operand_end(const CToken *token) {
    return token->kind == CTOKEN_NAME || token->kind == CTOKEN_NUMBER
           || token->kind == CTOKEN_STRING || c_token_is(token, ")") || c_token_is(token, "]");
}

static void add_pointer(Vec *pointers, Str expression, Str how) {
    for (size_t i = 0; i < pointers->count; i++) {
        if (str_equal(((LinePointer *)vec_at(pointers, i))->expression, expression)) {
            return;
        }
    }
    if (pointers->count < POINTER_CHECK_LIMIT) {
        *(LinePointer *)vec_push(pointers) = (LinePointer){ expression, how };
    }
}

/* The chains of the line (`p`, `p->next->x`, `a[i].v`): every prefix followed by '->' or '['
   is dereferenced, and so is a whole chain under a unary '*'. With `whole`, each complete
   chain is listed too, as something passed on the line. */
static Vec line_pointers(Arena *arena, Str line, bool whole) {
    Vec pointers;
    vec_init(&pointers, arena, sizeof(LinePointer));
    Vec tokens = c_lex(arena, line);
    const CToken *items = tokens.items;
    for (size_t i = 0; i < tokens.count; i++) {
        bool after_member = i > 0
                            && (c_token_is(&items[i - 1], ".") || c_token_is(&items[i - 1], "->"));
        if (items[i].kind != CTOKEN_NAME || after_member || c_is_keyword(items[i].text)
            || (i + 1 < tokens.count && c_token_is(&items[i + 1], "("))) {
            continue;
        }
        bool is_starred = i > 0 && c_token_is(&items[i - 1], "*")
                          && (i == 1 || !is_operand_end(&items[i - 2]));
        size_t begin = (size_t)items[i].column;
        size_t end = begin + items[i].text.length;
        size_t at = i + 1;
        while (at < tokens.count) {
            if ((c_token_is(&items[at], "->") || c_token_is(&items[at], "."))
                && at + 1 < tokens.count && items[at + 1].kind == CTOKEN_NAME) {
                if (c_token_is(&items[at], "->")) {
                    add_pointer(&pointers, str_slice(line, begin, end), STR_LIT("->"));
                }
                end = (size_t)items[at + 1].column + items[at + 1].text.length;
                at += 2;
            } else if (c_token_is(&items[at], "[")) {
                add_pointer(&pointers, str_slice(line, begin, end), STR_LIT("["));
                int depth = 0;
                while (at < tokens.count) {
                    depth += c_token_is(&items[at], "[") - c_token_is(&items[at], "]");
                    at += 1;
                    if (depth == 0) {
                        break;
                    }
                }
                end = (size_t)items[at - 1].column + 1;
            } else {
                break;
            }
        }
        if (is_starred) {
            add_pointer(&pointers, str_slice(line, begin, end), STR_LIT("*"));
        } else if (whole) {
            add_pointer(&pointers, str_slice(line, begin, end), (Str){ 0 });
        }
        i = at - 1;
    }
    return pointers;
}

/* "a = 1, p = 0x0": the frame's variables that the line names. */
static Str line_values(GdbSession *session, Arena *arena, int level, Str line) {
    Vec variables;
    Error error;
    if (!gdb_frame_variables(session, arena, level, &variables, &error)) {
        return (Str){ 0 };
    }
    Vec tokens = c_lex(arena, line);
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t v = 0; v < variables.count; v++) {
        const GdbVariable *variable = vec_at(&variables, v);
        bool is_named = false;
        for (size_t t = 0; t < tokens.count && !is_named; t++) {
            const CToken *token = vec_at(&tokens, t);
            const CToken *before = t > 0 ? vec_at(&tokens, t - 1) : nullptr;
            is_named = token->kind == CTOKEN_NAME && str_equal(token->text, variable->name)
                       && (before == nullptr
                           || (!c_token_is(before, ".") && !c_token_is(before, "->")));
        }
        if (is_named) {
            str_builder_append_format(&text, "%s%.*s = %.*s", text.length > 0 ? ", " : "",
                                      STR_PRINT(variable->name),
                                      STR_PRINT(shorten(arena, variable->value)));
        }
    }
    return str_builder_result(&text);
}

static bool select_frame(GdbSession *session, Arena *arena, int level) {
    MiRecord answer;
    Error error;
    return gdb_session_command(session, arena, str_format(arena, "-stack-select-frame %d", level),
                               30.0, &answer, &error);
}

/* Evaluates each pointer of the line in frame `level`: NULL, or memory that cannot be read. */
static void check_pointers(GdbSession *session, Arena *arena, int level, const Vec *pointers,
                           Str callee, GdbExplanation *explanation) {
    if (pointers->count == 0 || !select_frame(session, arena, level)) {
        return;
    }
    for (size_t i = 0; i < pointers->count; i++) {
        const LinePointer *pointer = vec_at(pointers, i);
        Str value;
        Error error;
        uint64_t address;
        if (!gdb_session_evaluate(session, arena, pointer->expression, &value, &error)
            || !pointer_value(value, &address)) {
            continue;
        }
        Str bytes;
        if (pointer->how.length == 0) {
            if (address < 0x10000) {
                add_line(arena, explanation,
                         "'%.*s' vale NULL (0x%llx) nesta linha: passar NULL para %.*s e a causa "
                         "mais provavel",
                         STR_PRINT(pointer->expression), (unsigned long long)address,
                         STR_PRINT(callee));
            }
        } else if (address < 0x10000) {
            add_line(arena, explanation,
                     "'%.*s' vale NULL (0x%llx) e e acessado com '%.*s' nesta linha",
                     STR_PRINT(pointer->expression), (unsigned long long)address,
                     STR_PRINT(pointer->how));
        } else if (!gdb_session_read_memory(session, arena, address, 1, &bytes)) {
            add_line(arena, explanation,
                     "'%.*s' = 0x%llx aponta para memoria que nao pode ser lida (ponteiro "
                     "invalido, liberado ou fora do bloco)",
                     STR_PRINT(pointer->expression), (unsigned long long)address);
        }
    }
    (void)select_frame(session, arena, 0);
}

/* ------------------------------------------------------------------ causes */

/* gdb names a DLL's function "ucrtbase!abort": the function without its module. */
static Str without_module(Str function) {
    size_t bang;
    return str_find(function, STR_LIT("!"), &bang) ? str_slice(function, bang + 1, function.length)
                                                   : function;
}

static bool is_abort_function(Str function) {
    function = without_module(function);
    for (size_t i = 0; i < sizeof ABORT_FUNCTIONS / sizeof ABORT_FUNCTIONS[0]; i++) {
        if (str_equal(function, str_from_cstr(ABORT_FUNCTIONS[i]))) {
            return true;
        }
    }
    return false;
}

/* The last line of the program's output that reports a failed assert. */
static Str assert_message(GdbSession *session, Arena *arena) {
    Str output = gdb_session_output(session, arena);
    Str found = { 0 };
    size_t start = 0;
    while (start < output.length) {
        size_t end = start;
        while (end < output.length && output.data[end] != '\n') {
            end += 1;
        }
        Str line = str_trim(str_slice(output, start, end));
        size_t at;
        if (str_find(line, STR_LIT("Assertion failed"), &at)
            || str_find(line, STR_LIT("assertion"), &at)) {
            found = line;
        }
        start = end + 1;
    }
    return found;
}

/* The C cause replaces the one read from the instruction alone ("causa: ..."). */
static void replace_cause(GdbExplanation *explanation) {
    Str *lines = explanation->lines.items;
    size_t kept = 0;
    for (size_t i = 0; i < explanation->lines.count; i++) {
        if (!str_starts_with(lines[i], STR_LIT("causa: "))) {
            lines[kept++] = lines[i];
        }
    }
    explanation->lines.count = kept;
}

/* The condition of an assert written on the line: "p->x == 2"; empty when none. */
static Str assert_condition(Str line) {
    size_t at;
    if (!str_find(line, STR_LIT("assert"), &at)) {
        return (Str){ 0 };
    }
    size_t open = at + 6;
    while (open < line.length && line.data[open] == ' ') {
        open += 1;
    }
    if (open == line.length || line.data[open] != '(') {
        return (Str){ 0 };
    }
    int depth = 0;
    for (size_t i = open; i < line.length; i++) {
        depth += (line.data[i] == '(') - (line.data[i] == ')');
        if (depth == 0) {
            return str_trim(str_slice(line, open + 1, i));
        }
    }
    return (Str){ 0 };
}

static int frames_of(const GdbExplanation *explanation, Str function) {
    int count = 0;
    for (size_t f = 0; f < explanation->frames.count && function.length > 0; f++) {
        count += str_equal(((GdbFrame *)vec_at(&explanation->frames, f))->function, function);
    }
    return count;
}

/* Returns whether a cause was found (the pointers are then not the point). */
static bool explain_signal(GdbSession *session, Arena *arena, const GdbStop *stop,
                           const GdbFrame *frame, size_t frame_index, Str text,
                           GdbExplanation *explanation) {
    bool is_abort = str_equal(stop->signal, STR_LIT("SIGABRT"));
    for (size_t f = 0; f < frame_index && !is_abort; f++) {
        is_abort = is_abort_function(((GdbFrame *)vec_at(&explanation->frames, f))->function);
    }
    if (is_abort) {
        replace_cause(explanation);
        explanation->cause = STR_LIT("abort");
        add_line(arena, explanation,
                 "causa: o programa chamou abort() (um assert que falhou termina assim)");
        Str condition = assert_condition(text);
        if (condition.length > 0) {
            add_line(arena, explanation, "assert que falhou: %.*s", STR_PRINT(condition));
        }
        Str message = assert_message(session, arena);
        if (message.length > 0) {
            add_line(arena, explanation, "mensagem do programa: %.*s", STR_PRINT(message));
        }
        return true;
    }
    if (str_equal(stop->signal, STR_LIT("SIGFPE"))) {
        replace_cause(explanation);
        explanation->cause = STR_LIT("division-by-zero");
        add_line(arena, explanation,
                 "causa: divisao inteira por zero (ou o menor inteiro dividido por -1) nesta "
                 "linha");
        return true;
    }
    int repeats = frames_of(explanation, frame->function);
    if (repeats >= GDB_RECURSION_FRAMES) {
        replace_cause(explanation);
        explanation->cause = STR_LIT("stack-overflow");
        add_line(arena, explanation,
                 "causa provavel: recursao sem fim: %.*s aparece %d vezes nas %zu primeiras "
                 "chamadas da pilha (estouro de pilha); confira a condicao de parada",
                 STR_PRINT(frame->function), repeats, explanation->frames.count);
        return true;
    }
    return false;
}

void gdb_explain_c(GdbSession *session, Arena *arena, const GdbStop *stop,
                   GdbExplanation *explanation) {
    const GdbFrame *frame = nullptr;
    size_t frame_index = 0;
    GdbLibrary first_library = { 0 };
    for (size_t f = 0; f < explanation->frames.count && frame == nullptr; f++) {
        const GdbFrame *candidate = vec_at(&explanation->frames, f);
        GdbLibrary library;
        if (gdb_session_library_of(session, arena, candidate->address, &library)) {
            first_library = f == 0 ? library : first_library;
            continue;
        }
        if (is_abort_function(candidate->function)) {
            continue;                   /* the C runtime's _assert stub inside the program */
        }
        if (!is_project_c_frame(session, arena, candidate)) {
            return;                     /* the program's first frame is not C */
        }
        frame = candidate;
        frame_index = f;
    }
    if (frame == nullptr) {
        return;
    }
    Str text = source_line(arena, frame->file, frame->line);
    Str where = str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(frame->file)), frame->line);
    Str callee = { 0 };
    if (frame_index == 0) {
        add_line(arena, explanation, "linha do C: %.*s: %.*s", STR_PRINT(where), STR_PRINT(text));
    } else {
        const GdbFrame *top = vec_at(&explanation->frames, 0);
        callee = top->function.length > 0 ? without_module(top->function)
                                          : STR_LIT("uma funcao de biblioteca");
        Str library = first_library.path.length > 0 ? file_name_of(first_library.path)
                                                    : STR_LIT("biblioteca");
        add_line(arena, explanation, "o crash foi dentro de %.*s (%.*s), chamada de %.*s: %.*s",
                 STR_PRINT(callee), STR_PRINT(library), STR_PRINT(where), STR_PRINT(text));
    }
    if (explain_signal(session, arena, stop, frame, frame_index, text, explanation)
        || str_equal(explanation->cause, STR_LIT("misaligned-sse"))) {
        return;                         /* the cause is known: the pointers are not the point */
    }
    Str values = line_values(session, arena, frame->level, text);
    if (values.length > 0) {
        add_line(arena, explanation, "valores nesta linha: %.*s", STR_PRINT(values));
    }
    Vec pointers = line_pointers(arena, text, frame_index > 0);
    check_pointers(session, arena, frame->level, &pointers, callee, explanation);
}
