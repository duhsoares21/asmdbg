/*
 * nasm/unit.c — compilation units and their nasm flags. See unit.h.
 */
#include "nasm/unit.h"

#include "base/file.h"
#include "base/json.h"
#include "base/process.h"
#include "nasm/text.h"

void nasm_unit_init(NasmUnit *unit, Arena *arena) {
    *unit = (NasmUnit){ .format = STR_LIT("win64"), .nasm = STR_LIT("nasm") };
    vec_init(&unit->defines, arena, sizeof(Str));
    vec_init(&unit->include_dirs, arena, sizeof(Str));
    vec_init(&unit->build_flags, arena, sizeof(Str));
}

Vec nasm_unit_include_prefixes(Arena *arena, const NasmUnit *unit) {
    Vec prefixes;
    vec_init(&prefixes, arena, sizeof(Str));
    for (size_t i = 0; i < unit->include_dirs.count; i++) {
        Str folder = *(Str *)vec_at(&unit->include_dirs, i);
        bool has_slash = str_ends_with(folder, STR_LIT("/")) || str_ends_with(folder, STR_LIT("\\"));
        *(Str *)vec_push(&prefixes) = has_slash ? folder
                                                : str_format(arena, "%.*s/", STR_PRINT(folder));
    }
    return prefixes;
}

Vec nasm_unit_arguments(Arena *arena, const NasmUnit *unit) {
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    *(Str *)vec_push(&arguments) = STR_LIT("-f");
    *(Str *)vec_push(&arguments) = unit->format;
    for (size_t i = 0; i < unit->defines.count; i++) {
        Str define = *(Str *)vec_at(&unit->defines, i);
        *(Str *)vec_push(&arguments) = str_format(arena, "-D%.*s", STR_PRINT(define));
    }
    Vec prefixes = nasm_unit_include_prefixes(arena, unit);
    for (size_t i = 0; i < prefixes.count; i++) {
        Str prefix = *(Str *)vec_at(&prefixes, i);
        *(Str *)vec_push(&arguments) = str_format(arena, "-I%.*s", STR_PRINT(prefix));
    }
    return arguments;
}

/* ------------------------------------------------------------------ command lines */

Vec nasm_split_command(Arena *arena, Str command) {
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    StrBuilder current;
    str_builder_init(&current, arena);
    bool in_argument = false;
    bool in_quote = false;
    size_t at = 0;
    while (at < command.length) {
        char c = command.data[at];
        if (c == '\\') {
            size_t end = at;
            while (end < command.length && command.data[end] == '\\') {
                end += 1;
            }
            size_t count = end - at;
            bool before_quote = end < command.length && command.data[end] == '"';
            /* Before a quote, each pair is one backslash and an odd one escapes the quote. */
            size_t kept = before_quote ? count / 2 : count;
            for (size_t i = 0; i < kept; i++) {
                str_builder_append_char(&current, '\\');
            }
            at = end;
            if (before_quote && count % 2 == 1) {
                str_builder_append_char(&current, '"');
                at += 1;
            }
            in_argument = true;
            continue;
        }
        if (c == '"') {
            in_quote = !in_quote;
            in_argument = true;
        } else if ((c == ' ' || c == '\t') && !in_quote) {
            if (in_argument) {
                *(Str *)vec_push(&arguments) = str_builder_result(&current);
                str_builder_init(&current, arena);
                in_argument = false;
            }
        } else {
            str_builder_append_char(&current, c);
            in_argument = true;
        }
        at += 1;
    }
    if (in_argument) {
        *(Str *)vec_push(&arguments) = str_builder_result(&current);
    }
    return arguments;
}

static Str argument_at(const Vec *arguments, size_t index) {
    return index < arguments->count ? *(Str *)vec_at(arguments, index) : (Str){ 0 };
}

/* -D, -d, -I and -i take their value joined ("-DX") or as the next argument ("-D X").
   Returns the number of arguments used, 0 when `argument` is none of them. */
static size_t read_valued_flag(Arena *arena, const Vec *arguments, size_t index,
                               NasmCommandFlags *flags) {
    static const struct { const char *flag; bool is_define; } valued[] = {
        { "-D", true }, { "-d", true }, { "-I", false }, { "-i", false },
    };
    Str argument = argument_at(arguments, index);
    for (size_t i = 0; i < sizeof valued / sizeof valued[0]; i++) {
        Str flag = str_from_cstr(valued[i].flag);
        if (!str_starts_with(argument, flag)) {
            continue;
        }
        Str value = str_slice(argument, flag.length, argument.length);
        size_t used = 1;
        if (value.length == 0) {
            value = argument_at(arguments, index + 1);
            used = 2;
        }
        *(Str *)vec_push(valued[i].is_define ? &flags->defines : &flags->include_dirs) =
            str_copy(arena, value);
        return used;
    }
    return 0;
}

NasmCommandFlags nasm_parse_command(Arena *arena, const Vec *arguments) {
    NasmCommandFlags flags = { .nasm = arguments->count > 0 ? argument_at(arguments, 0)
                                                            : STR_LIT("nasm") };
    vec_init(&flags.defines, arena, sizeof(Str));
    vec_init(&flags.include_dirs, arena, sizeof(Str));
    vec_init(&flags.build_flags, arena, sizeof(Str));
    size_t index = 1;
    while (index < arguments->count) {
        Str argument = argument_at(arguments, index);
        if (str_equal(argument, STR_LIT("-g"))
            || (str_starts_with(argument, STR_LIT("-O")) && argument.length > 2)) {
            *(Str *)vec_push(&flags.build_flags) = argument;
            index += 1;
            continue;
        }
        if (str_starts_with(argument, STR_LIT("-F"))) {
            Str value = str_slice(argument, 2, argument.length);
            bool is_joined = value.length > 0;
            if (!is_joined) {
                value = argument_at(arguments, index + 1);
            }
            *(Str *)vec_push(&flags.build_flags) = str_format(arena, "-F%.*s", STR_PRINT(value));
            index += is_joined ? 1 : 2;
            continue;
        }
        size_t used = read_valued_flag(arena, arguments, index, &flags);
        if (used > 0) {
            index += used;
            continue;
        }
        if (str_equal(argument, STR_LIT("-f")) && index + 1 < arguments->count) {
            flags.format = argument_at(arguments, index + 1);
            index += 1;
        } else if (str_starts_with(argument, STR_LIT("-f")) && argument.length > 2) {
            flags.format = str_slice(argument, 2, argument.length);
        }
        index += 1;
    }
    return flags;
}

/* ------------------------------------------------------------------ compile_commands.json */

static bool has_asm_suffix(Str path) {
    Str name = file_name_of(path);
    size_t dot = name.length;
    while (dot > 0 && name.data[dot - 1] != '.') {
        dot -= 1;
    }
    if (dot == 0) {
        return false;
    }
    Str suffix = str_slice(name, dot - 1, name.length);
    return nasm_equal_ignoring_case(suffix, STR_LIT(".asm"))
           || nasm_equal_ignoring_case(suffix, STR_LIT(".nasm"));
}

static Str member_string(const Value *object, const char *key) {
    const Value *value = value_object_get(object, str_from_cstr(key));
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

/* One entry of compile_commands.json: its arguments, given as a list or as one string. */
static bool entry_arguments(Arena *arena, const Value *entry, Vec *arguments) {
    const Value *list = value_object_get(entry, STR_LIT("arguments"));
    if (list != nullptr && list->kind == VALUE_ARRAY) {
        vec_init(arguments, arena, sizeof(Str));
        for (size_t i = 0; i < list->items.count; i++) {
            const Value *item = value_array_at(list, i);
            if (item->kind != VALUE_STRING) {
                return false;
            }
            *(Str *)vec_push(arguments) = item->string;
        }
        return true;
    }
    const Value *command = value_object_get(entry, STR_LIT("command"));
    if (command == nullptr || command->kind != VALUE_STRING) {
        return false;
    }
    *arguments = nasm_split_command(arena, command->string);
    return true;
}

bool nasm_read_compile_commands(Arena *arena, Str build_dir, Vec *units, Error *error) {
    Str path = file_join(arena, build_dir, STR_LIT("compile_commands.json"));
    vec_init(units, arena, sizeof(NasmUnit));
    if (!file_exists(path)) {
        error_set(error, "nao encontrado: %.*s", STR_PRINT(path));
        return false;
    }
    Str text;
    Value *entries;
    if (!file_read_all(arena, path, &text, error) || !json_parse(arena, text, &entries, error)) {
        return false;
    }
    if (entries->kind != VALUE_ARRAY) {
        error_set(error, "%.*s: esperada uma lista de comandos", STR_PRINT(path));
        return false;
    }
    for (size_t i = 0; i < entries->items.count; i++) {
        const Value *entry = value_array_at(entries, i);
        Str file = entry->kind == VALUE_OBJECT ? member_string(entry, "file") : (Str){ 0 };
        if (file.length == 0) {
            error_set(error, "%.*s: comando %zu sem \"file\"", STR_PRINT(path), i);
            return false;
        }
        Str directory = member_string(entry, "directory");
        if (directory.length == 0) {
            directory = build_dir;
        }
        Str source = file_join(arena, directory, file);
        if (!has_asm_suffix(source)) {
            continue;
        }
        Vec arguments;
        if (!entry_arguments(arena, entry, &arguments)) {
            error_set(error, "%.*s: comando %zu sem \"arguments\" nem \"command\"",
                      STR_PRINT(path), i);
            return false;
        }
        NasmCommandFlags flags = nasm_parse_command(arena, &arguments);
        NasmUnit *unit = vec_push(units);
        *unit = (NasmUnit){
            .source = file_full_path(arena, source),
            .cwd = directory,
            .format = flags.format.length > 0 ? flags.format : STR_LIT("win64"),
            .defines = flags.defines,
            .include_dirs = flags.include_dirs,
            .nasm = flags.nasm,
            .origin = NASM_UNIT_FROM_COMPILE_COMMANDS,
            .build_flags = flags.build_flags,
        };
    }
    return true;
}

/* ------------------------------------------------------------------ project units */

static bool contains(const Vec *strings, Str text) {
    for (size_t i = 0; i < strings->count; i++) {
        if (str_equal(*(Str *)vec_at(strings, i), text)) {
            return true;
        }
    }
    return false;
}

/* Appends the items of `extra` that `list` does not have yet. */
static void add_missing(Vec *list, const Vec *extra) {
    for (size_t i = 0; i < extra->count; i++) {
        Str item = *(Str *)vec_at(extra, i);
        if (!contains(list, item)) {
            *(Str *)vec_push(list) = item;
        }
    }
}

static bool pick_nasm(Arena *arena, Str candidate, Str toolchain_nasm, Str *nasm, Error *error) {
    Str found;
    if (candidate.length > 0 && process_find_program(arena, candidate, &found)) {
        *nasm = candidate;
        return true;
    }
    if (toolchain_nasm.length > 0) {
        *nasm = toolchain_nasm;
        return true;
    }
    if (process_find_program(arena, STR_LIT("nasm"), &found)) {
        *nasm = found;
        return true;
    }
    error_set(error, "NASM nao encontrado: baixe as ferramentas (aba Ferramentas da UI ou "
                     "'asmdbg tools install')");
    return false;
}

static Vec copy_strings(Arena *arena, const Vec *strings) {
    Vec copy;
    vec_init(&copy, arena, sizeof(Str));
    for (size_t i = 0; i < strings->count; i++) {
        *(Str *)vec_push(&copy) = *(Str *)vec_at(strings, i);
    }
    return copy;
}

bool nasm_load_units(Arena *arena, const NasmProjectSources *project, Vec *units,
                     Error *error) {
    vec_init(units, arena, sizeof(NasmUnit));
    if (project->build_dir.length > 0
        && !nasm_read_compile_commands(arena, project->build_dir, units, error)) {
        return false;
    }
    for (size_t i = 0; i < units->count; i++) {
        NasmUnit *unit = vec_at(units, i);
        add_missing(&unit->defines, &project->defines);
        add_missing(&unit->include_dirs, &project->include_dirs);
        add_missing(&unit->build_flags, &project->nasm_flags);
        unit->overlay = project->overlay;
        Str candidate = project->nasm.length > 0 ? project->nasm : unit->nasm;
        if (!pick_nasm(arena, candidate, project->toolchain_nasm, &unit->nasm, error)) {
            return false;
        }
    }
    size_t from_build = units->count;
    for (size_t i = 0; i < project->sources.count; i++) {
        Str source = *(Str *)vec_at(&project->sources, i);
        bool is_known = false;
        for (size_t j = 0; j < from_build && !is_known; j++) {
            is_known = file_same_path(((NasmUnit *)vec_at(units, j))->source, source);
        }
        if (is_known) {
            continue;
        }
        NasmUnit unit;
        nasm_unit_init(&unit, arena);
        unit.source = file_full_path(arena, source);
        unit.cwd = project->cwd.length > 0 ? project->cwd : project->root;
        unit.format = project->format;
        unit.defines = copy_strings(arena, &project->defines);
        unit.include_dirs = copy_strings(arena, &project->include_dirs);
        unit.build_flags = copy_strings(arena, &project->nasm_flags);
        unit.overlay = project->overlay;
        if (!pick_nasm(arena, project->nasm, project->toolchain_nasm, &unit.nasm, error)) {
            return false;
        }
        *(NasmUnit *)vec_push(units) = unit;
    }
    if (units->count == 0 && !project->allows_no_units) {
        error_set(error, "nenhum fonte .asm encontrado (sources/build_dir) a partir de %.*s",
                  STR_PRINT(project->root));
        return false;
    }
    return true;
}
