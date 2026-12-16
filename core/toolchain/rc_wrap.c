/*
 * toolchain/rc_wrap.c — windres with paths that have spaces. See rc_wrap.h.
 */
#include "toolchain/rc_wrap.h"

#include <string.h>

#include "base/file.h"
#include "base/process.h"
#include "base/vec.h"

/* The options of the preprocessor, which take a value, and their gcc flag. */
typedef struct {
    const char *option;
    char flag;                  /* 'I', 'D' or 'U' */
} PreprocessorOption;

static const PreprocessorOption PREPROCESSOR_OPTIONS[] = {
    { "-I", 'I' }, { "--include-dir", 'I' }, { "-D", 'D' }, { "--define", 'D' },
    { "-U", 'U' }, { "--undefine", 'U' },
};

/* windres options that take the next argument as their value. */
static const char *const OPTIONS_WITH_VALUE[] = {
    "-O", "--output-format", "-F", "--target", "-c", "--codepage", "-l", "--language", "-J",
    "--input-format", "--preprocessor", "--preprocessor-arg",
};

typedef struct {
    char flag;
    Str value;
} Definition;

typedef struct {
    Vec preprocessor;           /* Definition */
    Vec other;                  /* Str: the other options, with their values */
    Vec positional;             /* Str: the source and the output */
} RcArguments;

static char preprocessor_flag(Str option) {
    for (size_t i = 0; i < sizeof PREPROCESSOR_OPTIONS / sizeof PREPROCESSOR_OPTIONS[0]; i++) {
        if (str_equal(option, str_from_cstr(PREPROCESSOR_OPTIONS[i].option))) {
            return PREPROCESSOR_OPTIONS[i].flag;
        }
    }
    return '\0';
}

static bool takes_value(Str option) {
    for (size_t i = 0; i < sizeof OPTIONS_WITH_VALUE / sizeof OPTIONS_WITH_VALUE[0]; i++) {
        if (str_equal(option, str_from_cstr(OPTIONS_WITH_VALUE[i]))) {
            return true;
        }
    }
    return false;
}

static void add_definition(RcArguments *parsed, char flag, Str value) {
    *(Definition *)vec_push(&parsed->preprocessor) = (Definition){ flag, value };
}

/* Sorts the windres arguments into preprocessor options, other options and positionals,
   as rcwrap.py's parse() does. */
static RcArguments parse(Arena *arena, const Str *arguments, size_t count) {
    RcArguments parsed;
    vec_init(&parsed.preprocessor, arena, sizeof(Definition));
    vec_init(&parsed.other, arena, sizeof(Str));
    vec_init(&parsed.positional, arena, sizeof(Str));
    for (size_t i = 0; i < count; i++) {
        Str argument = arguments[i];
        char flag = preprocessor_flag(argument);
        size_t equals;
        if (flag != '\0' && i + 1 < count) {
            add_definition(&parsed, flag, arguments[++i]);
        } else if (str_starts_with(argument, STR_LIT("--"))
                   && str_find(argument, STR_LIT("="), &equals)
                   && preprocessor_flag(str_slice(argument, 0, equals)) != '\0') {
            add_definition(&parsed, preprocessor_flag(str_slice(argument, 0, equals)),
                           str_slice(argument, equals + 1, argument.length));
        } else if (argument.length > 2 && preprocessor_flag(str_slice(argument, 0, 2)) != '\0') {
            add_definition(&parsed, argument.data[1], str_slice(argument, 2, argument.length));
        } else if (takes_value(argument) && i + 1 < count) {
            *(Str *)vec_push(&parsed.other) = argument;
            *(Str *)vec_push(&parsed.other) = arguments[++i];
        } else if (argument.length > 1 && argument.data[0] == '-') {
            *(Str *)vec_push(&parsed.other) = argument;
        } else {
            *(Str *)vec_push(&parsed.positional) = argument;
        }
    }
    return parsed;
}

static bool has_space(Str text) {
    size_t at;
    return str_find(text, STR_LIT(" "), &at);
}

static bool needs_preprocessing(const RcArguments *parsed) {
    for (size_t i = 0; i < parsed->preprocessor.count; i++) {
        if (has_space(((Definition *)vec_at(&parsed->preprocessor, i))->value)) {
            return true;
        }
    }
    for (size_t i = 0; i < parsed->positional.count; i++) {
        if (has_space(*(Str *)vec_at(&parsed->positional, i))) {
            return true;
        }
    }
    return false;
}

typedef struct {
    StrBuilder output;
    StrBuilder problems;
    int exit_code;
} Results;

static bool run(Arena *arena, Str program, const Vec *arguments, Str folder, Results *results,
                Error *error) {
    ProcessCommand command = {
        .program = program,
        .arguments = arguments->items,
        .argument_count = arguments->count,
        .working_directory = folder,
    };
    ProcessOutput output;
    if (!process_run(arena, &command, &output, error)) {
        return false;
    }
    str_builder_append(&results->output, output.standard_output);
    str_builder_append(&results->problems, output.standard_error);
    results->exit_code = output.exit_code;
    return true;
}

static void push(Vec *arguments, Str argument) {
    *(Str *)vec_push(arguments) = argument;
}

/* The path itself when it has no space, else its short form; empty when there is none. */
static Str without_spaces(Arena *arena, Str path) {
    if (!has_space(path)) {
        return path;
    }
    Str short_form = file_short_path(arena, path);
    return has_space(short_form) ? (Str){ 0 } : short_form;
}

/* Preprocesses with gcc into `folder`\pre.rc, then compiles that file with windres. */
static bool compile_preprocessed(Arena *arena, Str windres, const RcArguments *parsed,
                                 Str folder, Results *results, Error *error) {
    Str source = *(Str *)vec_at(&parsed->positional, 0);
    Str object = *(Str *)vec_at(&parsed->positional, 1);
    Str gcc = file_join(arena, file_folder_of(windres), STR_LIT("gcc.exe"));
    Str preprocessed = file_join(arena, folder, STR_LIT("pre.rc"));
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    push(&arguments, STR_LIT("-E"));
    push(&arguments, STR_LIT("-xc"));
    push(&arguments, STR_LIT("-DRC_INVOKED"));
    for (size_t i = 0; i < parsed->preprocessor.count; i++) {
        const Definition *definition = vec_at(&parsed->preprocessor, i);
        push(&arguments, str_format(arena, "-%c%.*s", definition->flag,
                                    STR_PRINT(definition->value)));
    }
    push(&arguments, source);
    push(&arguments, STR_LIT("-o"));
    push(&arguments, preprocessed);
    if (!run(arena, gcc, &arguments, (Str){ 0 }, results, error)) {
        return false;
    }
    if (results->exit_code != 0) {
        return true;            /* gcc said why; its exit code becomes rcwrap's */
    }

    vec_init(&arguments, arena, sizeof(Str));
    for (size_t i = 0; i < parsed->other.count; i++) {
        push(&arguments, *(Str *)vec_at(&parsed->other, i));
    }
    for (size_t i = 0; i < parsed->preprocessor.count; i++) {
        const Definition *definition = vec_at(&parsed->preprocessor, i);
        Str include = definition->flag == 'I' ? without_spaces(arena, definition->value)
                                              : (Str){ 0 };
        if (include.length > 0) {
            push(&arguments, STR_LIT("-I"));
            push(&arguments, include);
        }
    }
    Str short_input = without_spaces(arena, preprocessed);
    push(&arguments, short_input.length > 0 ? short_input : preprocessed);
    push(&arguments, file_full_path(arena, object));
    Str source_folder = file_folder_of(file_full_path(arena, source));
    return run(arena, windres, &arguments, source_folder, results, error);
}

bool toolchain_rc_wrap(Arena *arena, const Str *arguments, size_t argument_count, Str *output,
                       Str *problems, int *exit_code, Error *error) {
    Results results = { .exit_code = 0 };
    str_builder_init(&results.output, arena);
    str_builder_init(&results.problems, arena);
    Str windres = arguments[0];
    RcArguments parsed = parse(arena, arguments + 1, argument_count - 1);
    bool ok;
    if (!needs_preprocessing(&parsed) || parsed.positional.count != 2) {
        Vec passed;
        vec_init(&passed, arena, sizeof(Str));
        for (size_t i = 1; i < argument_count; i++) {
            push(&passed, arguments[i]);
        }
        ok = run(arena, windres, &passed, (Str){ 0 }, &results, error);
    } else {
        Str folder;
        ok = file_make_temp_folder(arena, &folder, error);
        if (ok) {
            ok = compile_preprocessed(arena, windres, &parsed, folder, &results, error);
            file_remove_temp_folder(folder);
        }
    }
    *output = str_builder_result(&results.output);
    *problems = str_builder_result(&results.problems);
    *exit_code = results.exit_code;
    return ok;
}
