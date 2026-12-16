/*
 * analysis/c_declarations.c — the names a C file declares. See c_declarations.h.
 *
 * The reader works on the code tokens (preprocessor lines left out), with the matching
 * bracket of every '(', '[' and '{' found first, so skipping a group is one step. Each
 * function reads one construct and returns the position after it.
 */
#include "analysis/c_declarations.h"

#include <string.h>

typedef enum : uint8_t {
    WORD_NONE,                  /* an ordinary name */
    WORD_TYPE,                  /* int, char, _Bool... */
    WORD_QUALIFIER,             /* const, inline, register...: nothing to remember */
    WORD_STATIC,
    WORD_EXTERN,
    WORD_TYPEDEF,
    WORD_TAG,                   /* struct, union, enum */
    WORD_GROUP,                 /* __attribute__((...)) and the like: skipped with the group */
    WORD_TYPEOF,                /* typeof(...): a type with its group */
    WORD_STATEMENT,             /* if, return, case... */
    WORD_OTHER,                 /* sizeof, true, nullptr...: never declared */
} WordClass;

static const struct {
    const char *word;
    WordClass word_class;
} WORDS[] = {
    { "void", WORD_TYPE },          { "char", WORD_TYPE },
    { "short", WORD_TYPE },         { "int", WORD_TYPE },
    { "long", WORD_TYPE },          { "float", WORD_TYPE },
    { "double", WORD_TYPE },        { "signed", WORD_TYPE },
    { "unsigned", WORD_TYPE },      { "_Bool", WORD_TYPE },
    { "bool", WORD_TYPE },          { "_Complex", WORD_TYPE },
    { "_Imaginary", WORD_TYPE },    { "_Decimal32", WORD_TYPE },
    { "_Decimal64", WORD_TYPE },    { "_Decimal128", WORD_TYPE },
    { "__int128", WORD_TYPE },      { "__int64", WORD_TYPE },
    { "__signed__", WORD_TYPE },    { "auto", WORD_QUALIFIER },
    { "const", WORD_QUALIFIER },    { "volatile", WORD_QUALIFIER },
    { "restrict", WORD_QUALIFIER }, { "__restrict", WORD_QUALIFIER },
    { "__restrict__", WORD_QUALIFIER }, { "__const", WORD_QUALIFIER },
    { "__volatile__", WORD_QUALIFIER }, { "register", WORD_QUALIFIER },
    { "inline", WORD_QUALIFIER },   { "__inline", WORD_QUALIFIER },
    { "__inline__", WORD_QUALIFIER }, { "__forceinline", WORD_QUALIFIER },
    { "_Noreturn", WORD_QUALIFIER }, { "noreturn", WORD_QUALIFIER },
    { "_Thread_local", WORD_QUALIFIER }, { "thread_local", WORD_QUALIFIER },
    { "constexpr", WORD_QUALIFIER }, { "__extension__", WORD_QUALIFIER },
    { "__cdecl", WORD_QUALIFIER },  { "__stdcall", WORD_QUALIFIER },
    { "__fastcall", WORD_QUALIFIER }, { "static", WORD_STATIC },
    { "extern", WORD_EXTERN },      { "typedef", WORD_TYPEDEF },
    { "struct", WORD_TAG },         { "union", WORD_TAG },
    { "enum", WORD_TAG },           { "__attribute__", WORD_GROUP },
    { "__attribute", WORD_GROUP },  { "__declspec", WORD_GROUP },
    { "_Alignas", WORD_GROUP },     { "alignas", WORD_GROUP },
    { "__asm__", WORD_GROUP },      { "__asm", WORD_GROUP },
    { "asm", WORD_GROUP },          { "_Atomic", WORD_TYPEOF },
    { "typeof", WORD_TYPEOF },      { "typeof_unqual", WORD_TYPEOF },
    { "__typeof__", WORD_TYPEOF },  { "__typeof", WORD_TYPEOF },
    { "_BitInt", WORD_TYPEOF },     { "if", WORD_STATEMENT },
    { "else", WORD_STATEMENT },     { "while", WORD_STATEMENT },
    { "for", WORD_STATEMENT },      { "do", WORD_STATEMENT },
    { "switch", WORD_STATEMENT },   { "case", WORD_STATEMENT },
    { "default", WORD_STATEMENT },  { "return", WORD_STATEMENT },
    { "goto", WORD_STATEMENT },     { "break", WORD_STATEMENT },
    { "continue", WORD_STATEMENT }, { "_Static_assert", WORD_STATEMENT },
    { "static_assert", WORD_STATEMENT }, { "sizeof", WORD_OTHER },
    { "alignof", WORD_OTHER },      { "_Alignof", WORD_OTHER },
    { "_Generic", WORD_OTHER },     { "true", WORD_OTHER },
    { "false", WORD_OTHER },        { "nullptr", WORD_OTHER },
};

static WordClass word_class(Str name) {
    for (size_t i = 0; i < sizeof WORDS / sizeof WORDS[0]; i++) {
        if (str_equal(name, str_from_cstr(WORDS[i].word))) {
            return WORDS[i].word_class;
        }
    }
    return WORD_NONE;
}

bool c_is_keyword(Str name) {
    return word_class(name) != WORD_NONE;
}

const char *c_decl_kind_name(CDeclKind kind) {
    static const char *const NAMES[] = { "function", "prototype",  "variable", "extern", "parameter",
                                         "member",   "enumerator", "type",     "define" };
    return NAMES[kind];
}

/* ------------------------------------------------------------------ the parser */

typedef enum : uint8_t {
    CONTEXT_FILE,
    CONTEXT_BLOCK,
    CONTEXT_MEMBER,
    CONTEXT_PARAMETER,
} Context;

typedef struct {
    CFile *file;
    size_t *code;               /* code position -> index in file->tokens */
    size_t count;
    size_t *match;              /* code position of an opener -> its closer (count: none) */
} Parser;

static const CToken *token_at(const Parser *parser, size_t at) {
    static const CToken END = { .kind = CTOKEN_PUNCT };
    return at < parser->count ? vec_at(&parser->file->tokens, parser->code[at]) : &END;
}

static bool is(const Parser *parser, size_t at, const char *text) {
    return at < parser->count && c_token_is(token_at(parser, at), text);
}

static bool is_name(const Parser *parser, size_t at) {
    return at < parser->count && token_at(parser, at)->kind == CTOKEN_NAME;
}

static WordClass class_at(const Parser *parser, size_t at) {
    return is_name(parser, at) ? word_class(token_at(parser, at)->text) : WORD_OTHER;
}

/* The position after the group that opens at `at` (or after the token when it opens none). */
static size_t after(const Parser *parser, size_t at) {
    size_t close = parser->match[at];
    return close < parser->count ? close + 1 : at + 1;
}

static size_t closer(const Parser *parser, size_t at) {
    return parser->match[at] < parser->count ? parser->match[at] : parser->count;
}

static bool is_opener(const Parser *parser, size_t at) {
    return is(parser, at, "(") || is(parser, at, "[") || is(parser, at, "{");
}

static void declare(Parser *parser, size_t at, CDeclKind kind, Context context, bool is_static,
                    size_t visible_to, Str owner) {
    bool is_file_level = context == CONTEXT_FILE || context == CONTEXT_MEMBER;
    *(CDeclaration *)vec_push(&parser->file->declarations) = (CDeclaration){
        .name = token_at(parser, at)->text, .kind = kind, .is_file_level = is_file_level,
        .is_static = is_static, .token = parser->code[at],
        .visible_from = is_file_level ? 0 : at, .visible_to = visible_to, .owner = owner };
}

/* The end of an expression statement: after its ';', or at the '}' that closes the block. */
static size_t statement_end(const Parser *parser, size_t at, size_t end) {
    while (at < end) {
        if (is(parser, at, ";")) {
            return at + 1;
        }
        if (is(parser, at, "}")) {
            return at;
        }
        at = is_opener(parser, at) ? after(parser, at) : at + 1;
    }
    return end;
}

/* The first top-level `stop` (or ';', or `end`) from `at`. */
static size_t find_top(const Parser *parser, size_t at, size_t end, const char *stop) {
    while (at < end && !is(parser, at, stop) && !is(parser, at, ";")) {
        at = is_opener(parser, at) ? after(parser, at) : at + 1;
    }
    return at;
}

typedef struct {
    bool has_name;
    size_t name;
    bool is_function;
    bool has_parameters;        /* a function, or a pointer to one: (*f)(int x) */
    size_t parameters;          /* the '(' of the parameter list */
    size_t end;                 /* the ',', ';', '{', '=' or ':' that ended it, or the limit */
} Declarator;

/* One declarator: `*name[4]`, `(*callback)(int)`, `SDLCALL f(int x)`. The name is the last
   ordinary name before the parameters; a group before any name is a nested declarator. */
static Declarator read_declarator(const Parser *parser, size_t at, size_t limit) {
    Declarator declarator = { 0 };
    bool is_nested = false;     /* the name came from a group: (*p)(int) is not a function */
    while (at < limit) {
        if (is(parser, at, ",") || is(parser, at, ";") || is(parser, at, "{")
            || is(parser, at, "=") || is(parser, at, ":")) {
            break;
        }
        if (is(parser, at, "(")) {
            if (!declarator.has_name) {
                Declarator inner = read_declarator(parser, at + 1, closer(parser, at));
                declarator = inner;
                is_nested = inner.has_name;
            } else if (!declarator.has_parameters) {
                declarator.is_function = !is_nested;
                declarator.has_parameters = true;
                declarator.parameters = at;
            }
            at = after(parser, at);
            continue;
        }
        if (is(parser, at, "[")) {
            at = after(parser, at);
            continue;
        }
        WordClass word = class_at(parser, at);
        if ((word == WORD_GROUP || word == WORD_TYPEOF) && is(parser, at + 1, "(")) {
            at = after(parser, at + 1);
            continue;
        }
        if (word == WORD_NONE) {
            declarator = (Declarator){ .has_name = true, .name = at };
            is_nested = false;
        }
        at += 1;
    }
    declarator.end = at < limit ? at : limit;
    return declarator;
}

static size_t read_sequence(Parser *parser, size_t at, size_t end, Context context);
static size_t read_declaration(Parser *parser, size_t at, size_t limit, Context context,
                               size_t visible_to, Str owner);

/* Each parameter of the list opened at `open`, visible up to `visible_to`. */
static void read_parameters(Parser *parser, size_t open, size_t visible_to) {
    size_t end = closer(parser, open);
    size_t at = open + 1;
    while (at < end) {
        size_t stop = find_top(parser, at, end, ",");
        read_declaration(parser, at, stop, CONTEXT_PARAMETER, visible_to, (Str){ 0 });
        at = stop + 1;
    }
}

/* The enumerators of an enum body: the first name of each item. */
static void read_enumerators(Parser *parser, size_t open, Context context, size_t visible_to) {
    size_t end = closer(parser, open);
    size_t at = open + 1;
    while (at < end) {
        size_t stop = find_top(parser, at, end, ",");
        if (class_at(parser, at) == WORD_NONE) {
            declare(parser, at, CDECL_ENUMERATOR, context, false, visible_to, (Str){ 0 });
        }
        at = stop + 1;
    }
}

/* struct/union/enum [tag] [{ ... }] at `at`; returns the position after it. */
static size_t read_tagged(Parser *parser, size_t at, Context context, size_t visible_to,
                          Str owner) {
    bool is_enum = str_equal(token_at(parser, at)->text, STR_LIT("enum"));
    at += 1;
    while ((class_at(parser, at) == WORD_GROUP) && is(parser, at + 1, "(")) {
        at = after(parser, at + 1);
    }
    bool has_tag = class_at(parser, at) == WORD_NONE;
    size_t tag = at;
    at += has_tag;
    if (is_enum && is(parser, at, ":")) {          /* C23: enum E : int { ... } */
        while (at < parser->count && !is(parser, at, "{") && !is(parser, at, ";")) {
            at += 1;
        }
    }
    if (!is(parser, at, "{")) {
        return at;
    }
    if (has_tag) {
        declare(parser, tag, CDECL_TYPE, context == CONTEXT_MEMBER ? CONTEXT_FILE : context,
                false, visible_to, (Str){ 0 });
    }
    if (is_enum) {
        read_enumerators(parser, at, context == CONTEXT_MEMBER ? CONTEXT_FILE : context,
                         visible_to);
    } else {
        Str members_of = has_tag ? token_at(parser, tag)->text : owner;
        size_t end = closer(parser, at);
        size_t inside = at + 1;
        while (inside < end) {
            inside = read_declaration(parser, inside, end, CONTEXT_MEMBER, parser->count,
                                      members_of);
        }
    }
    return after(parser, at);
}

static CDeclKind kind_of(Context context, bool is_typedef, bool is_extern, bool is_function,
                         bool has_body) {
    if (is_typedef) {
        return CDECL_TYPE;
    }
    if (is_function) {
        return has_body ? CDECL_FUNCTION : CDECL_PROTOTYPE;
    }
    return context == CONTEXT_MEMBER      ? CDECL_MEMBER
           : context == CONTEXT_PARAMETER ? CDECL_PARAMETER
           : is_extern                    ? CDECL_EXTERN
                                          : CDECL_VARIABLE;
}

/* One declaration from `at`: its specifiers, then its declarators. A function definition
   ends with its body, read as a block; anything else with ';' (or at `limit`). */
static size_t read_declaration(Parser *parser, size_t at, size_t limit, Context context,
                               size_t visible_to, Str owner) {
    bool is_static = false;
    bool is_extern = false;
    bool is_typedef = false;
    bool has_base = false;
    while (at < limit && is_name(parser, at)) {
        WordClass word = class_at(parser, at);
        if (word == WORD_STATIC || word == WORD_EXTERN || word == WORD_TYPEDEF
            || word == WORD_QUALIFIER) {
            is_static = is_static || word == WORD_STATIC;
            is_extern = is_extern || word == WORD_EXTERN;
            is_typedef = is_typedef || word == WORD_TYPEDEF;
            at += 1;
        } else if (word == WORD_TYPE) {
            has_base = true;
            at += 1;
        } else if ((word == WORD_GROUP || word == WORD_TYPEOF) && is(parser, at + 1, "(")) {
            has_base = has_base || word == WORD_TYPEOF;
            at = after(parser, at + 1);
        } else if (word == WORD_TAG) {
            at = read_tagged(parser, at, context, visible_to, owner);
            has_base = true;
        } else if (word == WORD_NONE && !has_base) {
            has_base = true;    /* a typedef name, or a macro that decorates */
            at += 1;
        } else {
            break;
        }
    }
    while (at < limit) {
        Declarator declarator = read_declarator(parser, at, limit);
        size_t stop = declarator.end;
        bool has_body = context == CONTEXT_FILE && declarator.is_function
                        && is(parser, stop, "{");
        if (declarator.has_name) {
            CDeclKind kind = kind_of(context, is_typedef, is_extern, declarator.is_function,
                                     has_body);
            declare(parser, declarator.name, kind, context, is_static, visible_to, owner);
        }
        if (declarator.has_name && declarator.has_parameters && context != CONTEXT_PARAMETER) {
            size_t parameters = declarator.parameters;
            read_parameters(parser, parameters,
                            has_body ? closer(parser, stop) : closer(parser, parameters));
        }
        if (has_body) {
            read_sequence(parser, stop + 1, closer(parser, stop), CONTEXT_BLOCK);
            return after(parser, stop);
        }
        at = stop;
        if (is(parser, at, "=") || is(parser, at, ":")) {
            at = find_top(parser, at, limit, ",");
        }
        if (is(parser, at, ",") && context != CONTEXT_PARAMETER) {
            at += 1;
            continue;
        }
        if (is(parser, at, ";")) {
            return at + 1;
        }
        if (is(parser, at, "{")) {
            return after(parser, at);
        }
        return at < limit ? at + 1 : limit;
    }
    return limit;
}

/* Whether the block statement at `at` is a declaration. */
static bool starts_declaration(const Parser *parser, size_t at) {
    WordClass word = class_at(parser, at);
    if (word == WORD_TYPE || word == WORD_QUALIFIER || word == WORD_STATIC
        || word == WORD_EXTERN || word == WORD_TYPEDEF || word == WORD_TAG
        || word == WORD_TYPEOF) {
        return true;
    }
    if (word != WORD_NONE) {
        return false;
    }
    size_t next = at + 1;
    while (is(parser, next, "*") || class_at(parser, next) == WORD_QUALIFIER) {
        next += 1;
    }
    return class_at(parser, next) == WORD_NONE
           && (is(parser, next + 1, ";") || is(parser, next + 1, "=") || is(parser, next + 1, ",")
               || is(parser, next + 1, "[") || is(parser, next + 1, ")"));
}

/* A statement of a block that is not a declaration nor an expression: the keywords and
   labels. `next` is where reading goes on; false for anything else. */
static bool read_statement(Parser *parser, size_t at, size_t end, size_t *next) {
    Str word = token_at(parser, at)->text;
    if (class_at(parser, at) == WORD_NONE) {
        bool is_label = is(parser, at + 1, ":") && !is(parser, at + 2, ":");
        *next = at + 2;
        return is_label;
    }
    if (class_at(parser, at) != WORD_STATEMENT) {
        return false;
    }
    if (str_equal(word, STR_LIT("for")) && is(parser, at + 1, "(")) {
        size_t open = at + 1;
        size_t close = closer(parser, open);
        size_t body = close + 1;
        size_t loop_end = is(parser, body, "{") ? closer(parser, body)
                                                 : statement_end(parser, body, end);
        if (starts_declaration(parser, open + 1)) {
            size_t init_end = find_top(parser, open + 1, close, ";");
            read_declaration(parser, open + 1, init_end, CONTEXT_BLOCK, loop_end, (Str){ 0 });
        }
        *next = body;
    } else if (str_equal(word, STR_LIT("if")) || str_equal(word, STR_LIT("while"))
               || str_equal(word, STR_LIT("switch"))) {
        *next = is(parser, at + 1, "(") ? after(parser, at + 1) : at + 1;
    } else if (str_equal(word, STR_LIT("else")) || str_equal(word, STR_LIT("do"))) {
        *next = at + 1;
    } else if (str_equal(word, STR_LIT("case")) || str_equal(word, STR_LIT("default"))) {
        size_t colon = at + 1;
        while (colon < end && !is(parser, colon, ":")) {
            colon = is_opener(parser, colon) ? after(parser, colon) : colon + 1;
        }
        *next = colon + 1;
    } else {
        *next = statement_end(parser, at, end);
    }
    return true;
}

/* The statements of a file (CONTEXT_FILE) or of a block, from `at` to `end`. */
static size_t read_sequence(Parser *parser, size_t at, size_t end, Context context) {
    while (at < end) {
        size_t next;
        if (is(parser, at, ";") || is(parser, at, "}")) {
            at += 1;
        } else if (is(parser, at, "{")) {
            read_sequence(parser, at + 1, closer(parser, at), context);
            at = after(parser, at);
        } else if (context == CONTEXT_FILE && class_at(parser, at) == WORD_EXTERN
                   && token_at(parser, at + 1)->kind == CTOKEN_STRING) {
            at += 2;                                /* extern "C" */
        } else if (is(parser, at, "static_assert") || is(parser, at, "_Static_assert")) {
            at = statement_end(parser, at, end);
        } else if (context == CONTEXT_BLOCK && read_statement(parser, at, end, &next)) {
            at = next;
        } else if (context == CONTEXT_FILE || starts_declaration(parser, at)) {
            size_t visible_to = context == CONTEXT_FILE ? parser->count : end;
            size_t next_at = read_declaration(parser, at, end, context, visible_to, (Str){ 0 });
            at = next_at > at ? next_at : at + 1;
        } else {
            size_t next_at = statement_end(parser, at, end);
            at = next_at > at ? next_at : at + 1;
        }
    }
    return end;
}

/* ------------------------------------------------------------------ the file */

/* #define NAME: from its line to the end of the file. */
static void read_defines(CFile *file) {
    for (size_t i = 0; i + 2 < file->tokens.count; i++) {
        const CToken *hash = vec_at(&file->tokens, i);
        const CToken *word = vec_at(&file->tokens, i + 1);
        const CToken *name = vec_at(&file->tokens, i + 2);
        const CToken *before = i > 0 ? vec_at(&file->tokens, i - 1) : nullptr;
        bool starts_line = before == nullptr || !before->is_directive || before->line != hash->line;
        if (hash->is_directive && starts_line && c_token_is(hash, "#") && word->is_directive
            && c_token_is(word, "define") && name->is_directive && name->kind == CTOKEN_NAME) {
            size_t position = c_file_position(file, i + 2);
            *(CDeclaration *)vec_push(&file->declarations) = (CDeclaration){
                .name = name->text, .kind = CDECL_DEFINE, .is_file_level = true,
                .token = i + 2, .visible_from = position, .visible_to = file->code_count };
        }
    }
}

void c_declarations_read(CFile *file, Arena *arena, Str path, Str text) {
    *file = (CFile){ .path = path, .text = text };
    Str lower = str_lower(arena, path);
    file->is_header = str_ends_with(lower, STR_LIT(".h"));
    file->tokens = c_lex(arena, text);
    vec_init(&file->positions, arena, sizeof(size_t));
    vec_init(&file->declarations, arena, sizeof(CDeclaration));

    size_t total = file->tokens.count;
    size_t *code = arena_alloc(arena, (total + 1) * sizeof *code);
    size_t count = 0;
    for (size_t i = 0; i < total; i++) {
        *(size_t *)vec_push(&file->positions) = count;
        if (!((CToken *)vec_at(&file->tokens, i))->is_directive) {
            code[count++] = i;
        }
    }
    file->code_count = count;

    Parser parser = { .file = file, .code = code, .count = count };
    parser.match = arena_alloc(arena, (count + 1) * sizeof *parser.match);
    size_t *stack = arena_alloc(arena, (count + 1) * sizeof *stack);
    size_t depth = 0;
    for (size_t at = 0; at < count; at++) {
        parser.match[at] = count;
        if (is_opener(&parser, at)) {
            stack[depth++] = at;
        } else if (depth > 0
                   && (is(&parser, at, ")") || is(&parser, at, "]") || is(&parser, at, "}"))) {
            /* a closer of another kind (an #if branch left one open) closes up to its own */
            char open = is(&parser, at, ")") ? '(' : is(&parser, at, "]") ? '[' : '{';
            size_t level = depth;
            while (level > 0 && token_at(&parser, stack[level - 1])->text.data[0] != open) {
                level -= 1;
            }
            if (level > 0) {
                depth = level - 1;
                parser.match[stack[depth]] = at;
            }
        }
    }
    read_sequence(&parser, 0, count, CONTEXT_FILE);
    read_defines(file);
}

size_t c_file_position(const CFile *file, size_t token) {
    return token < file->positions.count ? *(size_t *)vec_at(&file->positions, token)
                                         : file->code_count;
}
