/*
 * analysis/c_compiler.c — gcc's diagnostics on the project's C sources. See c_compiler.h.
 */
#include "analysis/c_compiler.h"

#include "base/file.h"
#include "base/json.h"
#include "base/process.h"
#include "nasm/overlay.h"
#include "nasm/unit.h"

constexpr uint32_t COMPILE_TIMEOUT_MS = 120'000;

/* The cache forgets everything after this many compilations, so a long session of typing
   does not keep every old text. */
constexpr size_t CACHE_LIMIT = 256;

/* Where the build's compile_commands.json may be when the settings name no build folder:
   the folders asmdbg's own build uses (toolchain/cmake_build). */
static const char *const BUILD_FOLDERS[] = {
    "cmake-build-debug", "cmake-build-asmdbg", "cmake-build-release",
    "cmake-build-asmdbg-release", nullptr,
};

/* What gcc checks on top of the build's flags. They come first, so a -Wno-... of the build
   still wins. */
static const char *const CHECK_FLAGS[] = { "-Wall", "-Wextra", "-fanalyzer", nullptr };

/* Build flags that would change what gcc writes or how it reports. */
static const char *const DROPPED_WITH_VALUE[] = { "-o", "-MF", "-MT", "-MQ", "-MJ", nullptr };
static const char *const DROPPED[] = { "-c", "-S", "-E", "-MD", "-MMD", "-MP", "-M", "-MM",
                                       nullptr };

static bool is_one_of(Str word, const char *const *words) {
    for (const char *const *w = words; *w != nullptr; w++) {
        if (str_equal(word, str_from_cstr(*w))) {
            return true;
        }
    }
    return false;
}

static void push(Vec *strings, Str text) {
    *(Str *)vec_push(strings) = text;
}

/* ------------------------------------------------------------------ the cache */

typedef struct {
    Str path;
    FileStamp stamp;
} Dependency;

typedef struct {
    Str key;                    /* the flags and the text it was compiled with */
    Vec dependencies;           /* Dependency: every file gcc read */
    Str output;                 /* what gcc printed */
} Compilation;

void c_compiler_cache_init(CCompilerCache *cache) {
    arena_init(&cache->arena, 64 * 1024);
    map_init(&cache->entries, &cache->arena);
    cache->stored = 0;
}

void c_compiler_cache_free(CCompilerCache *cache) {
    arena_free(&cache->arena);
}

static const Compilation *cached(const CCompilerCache *cache, Str path, Str key) {
    const Compilation *compilation = cache != nullptr ? map_get(&cache->entries, path) : nullptr;
    if (compilation == nullptr || !str_equal(compilation->key, key)) {
        return nullptr;
    }
    for (size_t i = 0; i < compilation->dependencies.count; i++) {
        const Dependency *dependency = vec_at(&compilation->dependencies, i);
        FileStamp stamp;
        bool is_same = file_stamp(dependency->path, &stamp)
                       && stamp.write_time == dependency->stamp.write_time
                       && stamp.size == dependency->stamp.size;
        if (!is_same) {
            return nullptr;
        }
    }
    return compilation;
}

static void store(CCompilerCache *cache, Str path, Str key, const Vec *dependencies, Str output) {
    if (cache->stored >= CACHE_LIMIT) {
        c_compiler_cache_free(cache);
        c_compiler_cache_init(cache);
    }
    cache->stored += 1;
    Arena *arena = &cache->arena;
    Compilation *compilation = arena_alloc(arena, sizeof *compilation);
    compilation->key = str_copy(arena, key);
    compilation->output = str_copy(arena, output);
    vec_init(&compilation->dependencies, arena, sizeof(Dependency));
    for (size_t i = 0; i < dependencies->count; i++) {
        const Dependency *dependency = vec_at(dependencies, i);
        *(Dependency *)vec_push(&compilation->dependencies)
            = (Dependency){ str_copy(arena, dependency->path), dependency->stamp };
    }
    map_put(&cache->entries, str_copy(arena, path), compilation);
}

/* The files of a make rule written by -MD ("out.s: a.c b.h \ ..."), with their stamps. Paths
   escape spaces as "\ " and '#' as "\#", and a '$' is "$$". */
static Vec read_dependencies(Arena *arena, Str rule, Str cwd, Str skipped) {
    Vec dependencies;
    vec_init(&dependencies, arena, sizeof(Dependency));
    size_t at = 0;
    while (at + 1 < rule.length && !(rule.data[at] == ':' && str_is_space(rule.data[at + 1]))) {
        at += 1;
    }
    at += 1;
    while (at < rule.length) {
        while (at < rule.length && str_is_space(rule.data[at])) {
            at += 1;
        }
        StrBuilder path;
        str_builder_init(&path, arena);
        while (at < rule.length && !str_is_space(rule.data[at])) {
            char c = rule.data[at];
            bool is_escape = c == '\\' && at + 1 < rule.length
                             && (rule.data[at + 1] == ' ' || rule.data[at + 1] == '#');
            if (is_escape || (c == '$' && at + 1 < rule.length && rule.data[at + 1] == '$')) {
                at += 1;
                c = rule.data[at];
            }
            str_builder_append_char(&path, c);
            at += 1;
        }
        Str name = str_builder_result(&path);
        if (name.length == 0 || str_equal(name, STR_LIT("\\"))) {
            continue;
        }
        Str joined = file_is_absolute(name) ? name : file_join(arena, cwd, name);
        Str full = file_full_path(arena, joined);
        Dependency dependency = { full, { 0 } };
        if (!file_same_path(full, skipped) && file_stamp(full, &dependency.stamp)) {
            *(Dependency *)vec_push(&dependencies) = dependency;
        }
    }
    return dependencies;
}

/* ------------------------------------------------------------------ the command */

typedef struct {
    Str source;                 /* absolute */
    Str directory;
    Vec arguments;              /* Str: the whole command, the compiler first */
} BuildCommand;

/* The C commands (BuildCommand) of the compile_commands.json files the project may have. */
static Vec build_commands(Arena *arena, const Project *project) {
    Vec folders;
    vec_init(&folders, arena, sizeof(Str));
    if (project->build_dir.length > 0) {
        push(&folders, project->build_dir);
    }
    for (const char *const *name = BUILD_FOLDERS; *name != nullptr; name++) {
        push(&folders, file_join(arena, project->root, str_from_cstr(*name)));
    }
    Vec commands;
    vec_init(&commands, arena, sizeof(BuildCommand));
    for (size_t f = 0; f < folders.count; f++) {
        Str folder = *(Str *)vec_at(&folders, f);
        Str text;
        Value *entries;
        Error error;
        if (!file_read_all(arena, file_join(arena, folder, STR_LIT("compile_commands.json")),
                           &text, &error)
            || !json_parse(arena, text, &entries, &error) || entries->kind != VALUE_ARRAY) {
            continue;
        }
        for (size_t i = 0; i < entries->items.count; i++) {
            const Value *entry = value_array_at(entries, i);
            const Value *file = entry->kind == VALUE_OBJECT
                                    ? value_object_get(entry, STR_LIT("file")) : nullptr;
            const Value *directory = file != nullptr
                                         ? value_object_get(entry, STR_LIT("directory")) : nullptr;
            const Value *command = file != nullptr
                                       ? value_object_get(entry, STR_LIT("command")) : nullptr;
            const Value *list = file != nullptr
                                    ? value_object_get(entry, STR_LIT("arguments")) : nullptr;
            if (file == nullptr || file->kind != VALUE_STRING) {
                continue;
            }
            BuildCommand *build = vec_push(&commands);
            build->directory = directory != nullptr && directory->kind == VALUE_STRING
                                   ? directory->string : folder;
            build->source = file_full_path(arena, file_join(arena, build->directory, file->string));
            vec_init(&build->arguments, arena, sizeof(Str));
            if (list != nullptr && list->kind == VALUE_ARRAY) {
                for (size_t a = 0; a < list->items.count; a++) {
                    const Value *item = value_array_at(list, a);
                    if (item->kind == VALUE_STRING) {
                        push(&build->arguments, item->string);
                    }
                }
            } else if (command != nullptr && command->kind == VALUE_STRING) {
                build->arguments = nasm_split_command(arena, command->string);
            }
        }
    }
    return commands;
}

static const BuildCommand *command_for(const Vec *commands, Str source) {
    for (size_t i = 0; i < commands->count; i++) {
        const BuildCommand *command = vec_at(commands, i);
        if (command->arguments.count > 0 && file_same_path(command->source, source)) {
            return command;
        }
    }
    return nullptr;
}

/* The build's flags for `source`, without the compiler, the output, the source itself and
   what would change the report (-Werror turns warnings into errors). */
static void add_build_flags(Arena *arena, const BuildCommand *command, Vec *flags) {
    for (size_t a = 1; a < command->arguments.count; a++) {
        Str argument = *(Str *)vec_at(&command->arguments, a);
        if (is_one_of(argument, DROPPED_WITH_VALUE)) {
            a += 1;
        } else if (is_one_of(argument, DROPPED) || str_starts_with(argument, STR_LIT("-Werror"))
                   || str_starts_with(argument, STR_LIT("-fdiagnostics-color"))) {
            continue;
        } else if (argument.length > 0 && argument.data[0] != '-'
                   && file_same_path(file_full_path(arena, file_join(arena, command->directory,
                                                                     argument)),
                                     command->source)) {
            continue;
        } else {
            push(flags, argument);
        }
    }
}

/* ------------------------------------------------------------------ gcc's output */

/* The place `path` names, relative to the project root with '/', when it is the project's:
   inside the root and outside the build folders. */
static bool project_file(Arena *arena, const Project *project, Str cwd, Str path, Str *file) {
    Str full = file_full_path(arena, file_is_absolute(path) ? path : file_join(arena, cwd, path));
    Str relative = file_relative_path(arena, full, project->root);
    if (file_is_absolute(relative) || str_starts_with(relative, STR_LIT(".."))) {
        return false;
    }
    if (project->build_dir.length > 0
        && !str_starts_with(file_relative_path(arena, full, project->build_dir), STR_LIT(".."))) {
        return false;
    }
    if (str_starts_with(relative, STR_LIT("cmake-build-"))) {
        return false;
    }
    char *slashed = arena_alloc(arena, relative.length + 1);
    for (size_t i = 0; i < relative.length; i++) {
        slashed[i] = relative.data[i] == '\\' ? '/' : relative.data[i];
    }
    *file = (Str){ slashed, relative.length };
    return true;
}

typedef enum : uint8_t {
    LINE_OTHER,
    LINE_ERROR,
    LINE_WARNING,
    LINE_NOTE,
} LineKind;

typedef struct {
    LineKind kind;
    Str path;                   /* empty: no place (a message of the driver) */
    int line;                   /* 0: no line */
    Str message;                /* without the option */
    Str option;                 /* -Wunused-variable; empty: none */
} Diagnostic;

/* The number at the end of `text` after a ':', taken off `text`; -1 when there is none. */
static int take_number(Str *text) {
    size_t at = text->length;
    while (at > 0 && text->data[at - 1] >= '0' && text->data[at - 1] <= '9') {
        at -= 1;
    }
    if (at == text->length || at == 0 || text->data[at - 1] != ':') {
        return -1;
    }
    int number = 0;
    for (size_t i = at; i < text->length; i++) {
        number = number * 10 + (text->data[i] - '0');
    }
    text->length = at - 1;
    return number;
}

/* FILE:LINE:COLUMN: warning: MESSAGE [-Woption], or the same with error, fatal error or
   note; FILE alone for a message without a place. */
static Diagnostic read_diagnostic(Str line) {
    static const struct {
        const char *marker;
        LineKind kind;
    } MARKERS[] = {
        { ": fatal error: ", LINE_ERROR }, { ": error: ", LINE_ERROR },
        { ": warning: ", LINE_WARNING },   { ": note: ", LINE_NOTE },
    };
    Diagnostic diagnostic = { LINE_OTHER, { 0 }, 0, { 0 }, { 0 } };
    size_t best = line.length;
    for (size_t m = 0; m < sizeof MARKERS / sizeof MARKERS[0]; m++) {
        Str marker = str_from_cstr(MARKERS[m].marker);
        size_t found;
        if (str_find(line, marker, &found) && found < best) {
            best = found;
            diagnostic.kind = MARKERS[m].kind;
            diagnostic.message = str_slice(line, found + marker.length, line.length);
        }
    }
    if (diagnostic.kind == LINE_OTHER) {
        return diagnostic;
    }
    Str place = str_slice(line, 0, best);
    int last = take_number(&place);
    int first = last >= 0 ? take_number(&place) : -1;
    diagnostic.line = first >= 0 ? first : last > 0 ? last : 0;
    diagnostic.path = diagnostic.line > 0 ? place : (Str){ 0 };
    Str message = diagnostic.message;
    if (message.length > 3 && message.data[message.length - 1] == ']') {
        size_t open = message.length;
        while (open > 0 && message.data[open - 1] != '[') {
            open -= 1;
        }
        if (open > 0 && open < message.length && message.data[open] == '-') {
            diagnostic.option = str_slice(message, open, message.length - 1);
            diagnostic.message = str_trim(str_slice(message, 0, open - 1));
        }
    }
    return diagnostic;
}

/* "In function 'name':" (with ASCII or typographic quotes): the name; empty otherwise. */
static bool read_function(Arena *arena, Str line, Str *function) {
    size_t found;
    Str marker = STR_LIT(": In function ");
    if (!str_find(line, marker, &found)) {
        return false;
    }
    Str name = str_slice(line, found + marker.length, line.length);
    StrBuilder clean;
    str_builder_init(&clean, arena);
    for (size_t i = 0; i < name.length; i++) {
        char c = name.data[i];
        if (c == '\'' || c == ':') {
            continue;
        }
        const unsigned char *bytes = (const unsigned char *)name.data + i;
        if (bytes[0] == 0xE2 && i + 2 < name.length && bytes[1] == 0x80
            && (bytes[2] == 0x98 || bytes[2] == 0x99)) {
            i += 2;
            continue;
        }
        str_builder_append_char(&clean, c);
    }
    *function = str_builder_result(&clean);
    return true;
}

static const char *rule_of(const Diagnostic *diagnostic) {
    if (diagnostic->kind == LINE_ERROR) {
        return "CC003";
    }
    return str_starts_with(diagnostic->option, STR_LIT("-Wanalyzer-")) ? "CC002" : "CC001";
}

/* The option as [suppress] names it: "-Wuse-after-free=" without the '='. */
static Str subject_of(Str option) {
    if (option.length > 0 && option.data[option.length - 1] == '=') {
        option.length -= 1;
    }
    return option;
}

typedef struct {
    Arena *arena;
    const Project *project;
    Str cwd;
    Str source;                 /* relative to the root, for messages without a place */
    FindingList *findings;
} Reader;

static void read_output(const Reader *reader, Str output) {
    Arena *arena = reader->arena;
    Str function = { 0 };
    Finding *current = nullptr;
    size_t start = 0;
    while (start < output.length) {
        size_t end = start;
        while (end < output.length && output.data[end] != '\n') {
            end += 1;
        }
        Str line = str_slice(output, start, end);
        start = end + 1;
        if (line.length > 0 && line.data[line.length - 1] == '\r') {
            line.length -= 1;
        }
        Str name;
        if (read_function(arena, line, &name)) {
            function = name;
            continue;
        }
        if (str_find(line, STR_LIT(": At top level:"), &(size_t){ 0 })) {
            function = (Str){ 0 };
            continue;
        }
        Diagnostic diagnostic = read_diagnostic(line);
        Str file;
        FindingLocation place = { reader->source, 1 };
        bool is_ours = diagnostic.path.length > 0
                       && project_file(arena, reader->project, reader->cwd, diagnostic.path, &file);
        if (is_ours) {
            place = (FindingLocation){ file, diagnostic.line };
        }
        if (diagnostic.kind == LINE_NOTE) {
            bool is_new = current != nullptr && is_ours
                          && !(str_equal(place.file, current->location.file)
                               && place.line == current->location.line);
            for (size_t i = 0; is_new && i < current->related.count; i++) {
                const FindingLocation *seen = vec_at(&current->related, i);
                is_new = !(str_equal(seen->file, place.file) && seen->line == place.line);
            }
            if (is_new) {
                *(FindingLocation *)vec_push(&current->related) = place;
            }
            continue;
        }
        current = nullptr;
        bool has_place = is_ours || (diagnostic.kind == LINE_ERROR && diagnostic.path.length == 0);
        if (diagnostic.kind == LINE_OTHER || !has_place) {
            continue;
        }
        Str message = diagnostic.option.length > 0
                          ? str_format(arena, "%.*s [%.*s]", STR_PRINT(diagnostic.message),
                                       STR_PRINT(diagnostic.option))
                          : diagnostic.message;
        Finding *finding = finding_new(arena, rule_of(&diagnostic), place, message,
                                       is_ours ? function : (Str){ 0 });
        finding->subject = subject_of(diagnostic.option);
        current = finding_list_add(reader->findings, finding);
    }
}

/* Whether gcc stopped at a header it could not find. */
static bool misses_header(Str output) {
    size_t found;
    return str_find(output, STR_LIT("fatal error: "), &found)
           && str_find(str_slice(output, found, output.length),
                       STR_LIT("No such file or directory"), &found);
}

/* ------------------------------------------------------------------ one source */

static void check_source(Arena *arena, const Project *project, const CCompiler *compiler,
                         const Vec *commands, Str source, FindingList *findings) {
    Str text;
    Error error;
    Str relative;
    if (!project_file(arena, project, project->root, source, &relative)
        || !nasm_overlay_read(arena, project->overlay, source, &text, &error)) {
        return;
    }
    const BuildCommand *command = command_for(commands, source);
    Str cwd = command != nullptr ? command->directory : file_folder_of(source);
    Vec flags;
    vec_init(&flags, arena, sizeof(Str));
    for (const char *const *flag = CHECK_FLAGS; *flag != nullptr; flag++) {
        push(&flags, str_from_cstr(*flag));
    }
    if (command != nullptr) {
        add_build_flags(arena, command, &flags);
    } else {
        for (size_t i = 0; i < project->c_include_dirs.count; i++) {
            Str folder = *(Str *)vec_at(&project->c_include_dirs, i);
            push(&flags, str_format(arena, "-I%.*s", STR_PRINT(folder)));
        }
    }
    StrBuilder key;
    str_builder_init(&key, arena);
    str_builder_append(&key, compiler->gcc);
    str_builder_append(&key, cwd);
    for (size_t i = 0; i < flags.count; i++) {
        str_builder_append_char(&key, '\x1F');
        str_builder_append(&key, *(Str *)vec_at(&flags, i));
    }
    str_builder_append_char(&key, '\x1E');
    str_builder_append(&key, text);
    Str key_text = str_builder_result(&key);
    Str cache_path = str_lower(arena, source);
    const Compilation *compilation = cached(compiler->cache, cache_path, key_text);
    Str output;
    if (compilation != nullptr) {
        output = compilation->output;
    } else {
        NasmMaterialized copy;
        Str folder;
        if (!nasm_overlay_materialize(arena, project->overlay, source, &copy, &error)) {
            return;
        }
        if (!file_make_temp_folder(arena, &folder, &error)) {
            nasm_overlay_release(&copy);
            return;
        }
        Str rule_file = file_join(arena, folder, STR_LIT("source.d"));
        for (size_t i = 0; i < copy.extra_arguments.count; i++) {
            push(&flags, *(Str *)vec_at(&copy.extra_arguments, i));
        }
        push(&flags, STR_LIT("-fdiagnostics-plain-output"));
        push(&flags, STR_LIT("-S"));
        push(&flags, STR_LIT("-o"));
        push(&flags, file_join(arena, folder, STR_LIT("source.s")));
        push(&flags, STR_LIT("-MD"));
        push(&flags, STR_LIT("-MF"));
        push(&flags, rule_file);
        push(&flags, copy.source);
        ProcessCommand run = {
            .program = compiler->gcc,
            .arguments = flags.items,
            .argument_count = flags.count,
            .working_directory = cwd,
            .timeout_ms = COMPILE_TIMEOUT_MS,
        };
        ProcessOutput result;
        bool has_run = process_run(arena, &run, &result, &error);
        Str rule;
        bool has_rule = has_run && file_read_all(arena, rule_file, &rule, &error);
        Vec dependencies = has_rule ? read_dependencies(arena, rule, cwd, copy.source) : (Vec){ 0 };
        output = has_run ? nasm_overlay_restore_paths(arena, &copy, result.standard_error)
                         : (Str){ 0 };
        nasm_overlay_release(&copy);
        file_remove_temp_folder(folder);
        if (!has_run) {
            return;
        }
        if (has_rule && dependencies.count > 0 && compiler->cache != nullptr) {
            store(compiler->cache, cache_path, key_text, &dependencies, output);
        }
    }
    if (command == nullptr && misses_header(output)) {
        return;
    }
    Reader reader = { arena, project, cwd, relative, findings };
    read_output(&reader, output);
}

FindingList c_compiler_check(Arena *arena, const Project *project, const CCompiler *compiler) {
    FindingList findings;
    finding_list_init(&findings, arena);
    if (compiler == nullptr || compiler->gcc.length == 0 || project->c_sources.count == 0) {
        return findings;
    }
    Vec commands = build_commands(arena, project);
    for (size_t i = 0; i < project->c_sources.count; i++) {
        check_source(arena, project, compiler, &commands, *(Str *)vec_at(&project->c_sources, i),
                     &findings);
    }
    return findings;
}
