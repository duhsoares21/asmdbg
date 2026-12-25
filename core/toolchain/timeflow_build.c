/*
 * toolchain/timeflow_build.c — see timeflow_build.h.
 */
#include "toolchain/timeflow_build.h"

#include <string.h>

#include "base/file.h"
#include "base/glob.h"
#include "base/process.h"
#include "nasm/directives.h"
#include "nasm/preprocess.h"
#include "nasm/unit.h"
#include "timeflow/gas_instrument.h"
#include "timeflow/x64_ring.h"

static const char RUNTIME_SOURCE[] = {
#embed "../timeflow/target/tf_runtime.c"
};

static const char RUNTIME_LAYOUT[] = {
#embed "../timeflow/x64_layout.h"
};

static const char FOLDER_NAME[] = "build-timeflow";
static const char RUNTIME_FOLDER[] = "timeflow-runtime";

/* ------------------------------------------------------------------ tf-nasm */

/* "FILE:LINE" (FILE may have a drive's colon). */
static bool parse_frame(Str value, Str *file, int *line) {
    size_t colon = value.length;
    while (colon > 0 && value.data[colon - 1] != ':') {
        colon--;
    }
    if (colon < 2 || colon == value.length) {
        return false;
    }
    int number = 0;
    for (size_t i = colon; i < value.length; i++) {
        if (value.data[i] < '0' || value.data[i] > '9') {
            return false;
        }
        number = number * 10 + (value.data[i] - '0');
    }
    *file = str_slice(value, 0, colon - 1);
    *line = number;
    return number > 0;
}

/* The --recorder=N, --frame=FILE:LINE and --units=FILE options in front of the tool (the
   first only makes the rule differ between versions of the instrumentation); `first` = the tool's
   index. `units` (may be nullptr) gets the list of the project's units, empty without one. */
static bool read_frame_options(Arena *arena, const Str *arguments, size_t argument_count,
                               size_t *first, TfxOptions *options, Str *units, Error *error) {
    for (; *first < argument_count; *first += 1) {
        if (str_starts_with(arguments[*first], STR_LIT("--recorder="))) {
            continue;
        }
        if (str_starts_with(arguments[*first], STR_LIT("--units="))) {
            if (units != nullptr) {
                *units = str_slice(arguments[*first], 8, arguments[*first].length);
            }
            continue;
        }
        if (!str_starts_with(arguments[*first], STR_LIT("--frame="))) {
            break;
        }
        Str value = str_slice(arguments[*first], 8, arguments[*first].length);
        if (!parse_frame(value, &options->frame_file, &options->frame_line)) {
            error_set(error, "marcador de frame invalido: %.*s (use ARQUIVO:LINHA)",
                      STR_PRINT(value));
            return false;
        }
        options->frame_file = file_full_path(arena, options->frame_file);
    }
    return true;
}

/* nasm options whose value may come as the next argument. */
static bool takes_value(Str option) {
    static const char *const OPTIONS[] = {
        "-o", "-f", "-F", "-I", "-i", "-D", "-d", "-U", "-u", "-P", "-p", "-l", "-L",
        "-MF", "-MT", "-MQ", "-MD", nullptr,
    };
    for (size_t i = 0; OPTIONS[i] != nullptr; i++) {
        if (str_equal(option, str_from_cstr(OPTIONS[i]))) {
            return true;
        }
    }
    return false;
}

static void push(Vec *vec, Str text) {
    *(Str *)vec_push(vec) = text;
}

static bool run_nasm(Arena *arena, Str nasm, const Vec *arguments, Str cwd, Str *output,
                     Str *problems, int *exit_code, Error *error) {
    ProcessCommand command = {
        .program = nasm,
        .arguments = arguments->items,
        .argument_count = arguments->count,
        .working_directory = cwd,
    };
    ProcessOutput result;
    if (!process_run(arena, &command, &result, error)) {
        return false;
    }
    *output = result.standard_output;
    *problems = result.standard_error;
    *exit_code = result.exit_code;
    return true;
}

bool toolchain_tf_nasm(Arena *arena, const Str *arguments, size_t argument_count, Str *output,
                       Str *problems, int *exit_code, TfxStats *stats, Error *error) {
    memset(stats, 0, sizeof *stats);
    *output = (Str){ 0 };
    *problems = (Str){ 0 };
    *exit_code = 2;
    TfxOptions options = { 0 };
    size_t first = 0;
    if (!read_frame_options(arena, arguments, argument_count, &first, &options, nullptr,
                            error)) {
        return false;
    }
    if (first >= argument_count) {
        error_set(error, "falta o nasm");
        return false;
    }
    Str nasm = arguments[first];
    Str cwd = file_full_path(arena, STR_LIT("."));

    /* The unit's options, the object and the source. */
    Vec command;
    vec_init(&command, arena, sizeof(Str));
    Vec preprocess;
    vec_init(&preprocess, arena, sizeof(Str));
    Str object = { 0 };
    Str source = { 0 };
    for (size_t i = first; i < argument_count; i++) {
        Str argument = arguments[i];
        push(&command, argument);
        if (i == first) {
            continue;
        }
        bool has_value = takes_value(argument) && i + 1 < argument_count;
        if (str_equal(argument, STR_LIT("-o")) && has_value) {
            object = arguments[++i];
            push(&command, object);
            continue;
        }
        if (has_value) {
            push(&preprocess, argument);
            push(&preprocess, arguments[++i]);
            push(&command, arguments[i]);
            continue;
        }
        if (argument.length > 0 && argument.data[0] == '-') {
            push(&preprocess, argument);
        } else {
            source = argument;
        }
    }
    if (object.length == 0 || source.length == 0) {
        error_set(error, "tf-nasm precisa de -o OBJETO e da fonte");
        return false;
    }
    NasmCommandFlags flags = nasm_parse_command(arena, &command);
    NasmUnit unit;
    nasm_unit_init(&unit, arena);
    unit.source = file_is_absolute(source) ? source : file_join(arena, cwd, source);
    unit.cwd = cwd;
    unit.format = flags.format;
    unit.defines = flags.defines;
    unit.include_dirs = flags.include_dirs;
    unit.nasm = nasm;
    unit.build_flags = flags.build_flags;

    /* nasm -E with every option of the rule (the dependency file is written here). */
    Str preprocessed_path = str_format(arena, "%.*s.tf.i", STR_PRINT(object));
    Vec arguments_e;
    vec_init(&arguments_e, arena, sizeof(Str));
    push(&arguments_e, STR_LIT("-E"));
    for (size_t i = 0; i < preprocess.count; i++) {
        push(&arguments_e, *(Str *)vec_at(&preprocess, i));
    }
    push(&arguments_e, STR_LIT("-o"));
    push(&arguments_e, preprocessed_path);
    push(&arguments_e, source);
    if (!run_nasm(arena, nasm, &arguments_e, cwd, output, problems, exit_code, error)) {
        return false;
    }
    if (*exit_code != 0) {
        return true;
    }
    Str text;
    if (!file_read_all(arena, file_join(arena, cwd, preprocessed_path), &text, error)) {
        return false;
    }
    NasmDirectiveScan scan;
    if (!nasm_scan_directives(arena, &unit, &scan, error)) {
        return false;
    }
    Vec lines = nasm_trace_lines(arena, text, unit.source, cwd, &scan);
    Str instrumented = tfx_instrument(arena, &lines, &options, stats);
    Str instrumented_path = str_format(arena, "%.*s.tf.asm", STR_PRINT(object));
    if (!file_write_all(file_join(arena, cwd, instrumented_path), instrumented, error)) {
        return false;
    }

    /* Assembles the instrumented text with the format, the build flags and the include
       folders (incbin is read by the assembler, not the preprocessor). */
    Vec arguments_a;
    vec_init(&arguments_a, arena, sizeof(Str));
    if (flags.format.length > 0) {
        push(&arguments_a, STR_LIT("-f"));
        push(&arguments_a, flags.format);
    }
    for (size_t i = 0; i < flags.build_flags.count; i++) {
        push(&arguments_a, *(Str *)vec_at(&flags.build_flags, i));
    }
    for (size_t i = 0; i < flags.include_dirs.count; i++) {
        Str folder = *(Str *)vec_at(&flags.include_dirs, i);
        push(&arguments_a, str_format(arena, "-I%.*s", STR_PRINT(folder)));
    }
    push(&arguments_a, STR_LIT("-o"));
    push(&arguments_a, object);
    push(&arguments_a, instrumented_path);
    return run_nasm(arena, nasm, &arguments_a, cwd, output, problems, exit_code, error);
}

/* ------------------------------------------------------------------ tf-gcc */

static bool run_tool(Arena *arena, Str program, const Vec *arguments, Str cwd,
                     ProcessOutput *result, Error *error) {
    ProcessCommand command = {
        .program = program,
        .arguments = arguments->items,
        .argument_count = arguments->count,
        .working_directory = cwd,
    };
    return process_run(arena, &command, result, error);
}

/* The unit compiled as the rule asked, without recording (inline asm in AT&T syntax, LTO, or
   instrumented text the assembler refused): the program still builds, and the unit's writes
   are unseen. An empty `reason` = not a unit of the project (a library built from source in
   the same build): compiled as it is, without a warning. */
static bool compile_unrecorded(Arena *arena, Str gcc, const Vec *original, Str cwd, Str source,
                               Str object, Str reason, Str *output, Str *problems,
                               int *exit_code, Error *error) {
    /* an earlier recorded build's texts would give the analysis code that is not there */
    const char *const OLD[] = { "%.*s.tf.s", "%.*s.tf.nasm" };
    for (size_t i = 0; i < 2; i++) {
        Str path = file_join(arena, cwd, str_format(arena, OLD[i], STR_PRINT(object)));
        FileProblem ignored;
        if (file_exists(path) && !file_delete(path, &ignored)) {
            error_set(error, "nao consegui apagar %.*s", STR_PRINT(path));
            return false;
        }
    }
    ProcessOutput result;
    if (!run_tool(arena, gcc, original, cwd, &result, error)) {
        return false;
    }
    *output = result.standard_output;
    *problems = reason.length == 0
                    ? result.standard_error
                    : str_format(arena,
                                 "tf-gcc: aviso: %.*s compilado sem gravacao do TimeFlow (%.*s)\n"
                                 "%.*s", STR_PRINT(file_name_of(source)), STR_PRINT(reason),
                                 STR_PRINT(result.standard_error));
    *exit_code = result.exit_code;
    return true;
}

/* A path as the list of units writes it: absolute, '/' and lower case (Windows). */
static Str unit_key(Arena *arena, Str path) {
    Str full = str_lower(arena, file_full_path(arena, path));
    char *copy = arena_alloc(arena, full.length + 1);
    for (size_t i = 0; i < full.length; i++) {
        copy[i] = full.data[i] == '\\' ? '/' : full.data[i];
    }
    return (Str){ copy, full.length };
}

/* Whether `source` is in the list of the project's C units (`units`: one key per line). */
static bool is_project_unit(Arena *arena, Str units, Str cwd, Str source, bool *is_listed,
                            Error *error) {
    Str text;
    if (!file_read_all(arena, units, &text, error)) {
        return false;
    }
    Str key = unit_key(arena, file_is_absolute(source) ? source : file_join(arena, cwd, source));
    *is_listed = false;
    for (size_t start = 0; start < text.length && !*is_listed;) {
        size_t end = start;
        while (end < text.length && text.data[end] != '\n') {
            end++;
        }
        *is_listed = str_equal(str_trim(str_slice(text, start, end)), key);
        start = end + 1;
    }
    return true;
}

static Str first_lines(Arena *arena, Str text, int count) {
    size_t end = 0;
    for (int line = 0; line < count && end < text.length; line++) {
        while (end < text.length && text.data[end] != '\n') {
            end++;
        }
        end += end < text.length;
    }
    return str_trim(str_copy(arena, str_slice(text, 0, end)));
}

bool toolchain_tf_gcc(Arena *arena, const Str *arguments, size_t argument_count, Str *output,
                      Str *problems, int *exit_code, TfxStats *stats, Error *error) {
    memset(stats, 0, sizeof *stats);
    *output = (Str){ 0 };
    *problems = (Str){ 0 };
    *exit_code = 2;
    TfxOptions options = { 0 };
    size_t first = 0;
    Str units = { 0 };
    if (!read_frame_options(arena, arguments, argument_count, &first, &options, &units,
                            error)) {
        return false;
    }
    if (first >= argument_count) {
        error_set(error, "falta o gcc");
        return false;
    }
    Str gcc = arguments[first];
    Str cwd = file_full_path(arena, STR_LIT("."));
    Vec original;
    vec_init(&original, arena, sizeof(Str));
    Str object = { 0 };
    Str source = { 0 };
    bool has_compile = false;
    bool has_debug = false;
    bool has_intel = false;
    bool has_lto = false;
    for (size_t i = first + 1; i < argument_count; i++) {
        Str argument = arguments[i];
        push(&original, argument);
        if (str_equal(argument, STR_LIT("-o")) && i + 1 < argument_count) {
            object = arguments[++i];
            push(&original, object);
            continue;
        }
        has_compile = has_compile || str_equal(argument, STR_LIT("-c"));
        has_debug = has_debug || (str_starts_with(argument, STR_LIT("-g"))
                                  && !str_equal(argument, STR_LIT("-g0")));
        if (str_starts_with(argument, STR_LIT("-masm="))) {
            has_intel = str_equal(argument, STR_LIT("-masm=intel"));
        }
        has_lto = has_lto || str_starts_with(argument, STR_LIT("-flto"));
        if (str_ends_with(str_lower(arena, argument), STR_LIT(".c"))) {
            source = argument;
        }
    }
    if (!has_compile || object.length == 0 || source.length == 0) {
        error_set(error, "tf-gcc precisa de -c, -o OBJETO e da fonte .c");
        return false;
    }
    bool is_listed;
    if (units.length > 0 && !is_project_unit(arena, units, cwd, source, &is_listed, error)) {
        return false;
    }
    if (units.length > 0 && !is_listed) {
        return compile_unrecorded(arena, gcc, &original, cwd, source, object, (Str){ 0 },
                                  output, problems, exit_code, error);
    }
    if (has_lto) {
        return compile_unrecorded(arena, gcc, &original, cwd, source, object, STR_LIT("-flto"),
                                  output, problems, exit_code, error);
    }

    /* gcc -S with every option of the rule (the dependency file is written here) */
    Str assembly_path = str_format(arena, "%.*s.tf.gcc.s", STR_PRINT(object));
    Vec arguments_s;
    vec_init(&arguments_s, arena, sizeof(Str));
    for (size_t i = 0; i < original.count; i++) {
        Str argument = *(Str *)vec_at(&original, i);
        if (str_equal(argument, STR_LIT("-c"))) {
            push(&arguments_s, STR_LIT("-S"));
        } else if (str_equal(argument, STR_LIT("-o")) && i + 1 < original.count) {
            push(&arguments_s, argument);
            push(&arguments_s, assembly_path);
            i++;
        } else {
            push(&arguments_s, argument);
        }
    }
    push(&arguments_s, STR_LIT("-masm=intel"));
    if (!has_debug) {
        push(&arguments_s, STR_LIT("-g"));     /* the .loc lines give each instruction its line */
    }
    ProcessOutput compiled;
    if (!run_tool(arena, gcc, &arguments_s, cwd, &compiled, error)) {
        return false;
    }
    *output = compiled.standard_output;
    *problems = compiled.standard_error;
    *exit_code = compiled.exit_code;
    if (compiled.exit_code != 0) {
        return true;
    }
    Str text;
    if (!file_read_all(arena, file_join(arena, cwd, assembly_path), &text, error)) {
        return false;
    }
    size_t at;
    bool has_inline_asm = str_find(text, STR_LIT("\n#APP"), &at)
                          || str_find(text, STR_LIT("\n/APP"), &at);
    if (!has_intel && has_inline_asm) {
        return compile_unrecorded(arena, gcc, &original, cwd, source, object,
                                  STR_LIT("asm em linha na sintaxe AT&T"), output, problems,
                                  exit_code, error);
    }
    Str source_path = file_is_absolute(source) ? source : file_join(arena, cwd, source);
    TfxGasOutput instrumented = tfx_instrument_gas(arena, text, source_path, &options, stats);
    Str instrumented_path = str_format(arena, "%.*s.tf.s", STR_PRINT(object));
    Str analysis_path = str_format(arena, "%.*s.tf.nasm", STR_PRINT(object));
    if (!file_write_all(file_join(arena, cwd, instrumented_path), instrumented.assembly, error)
        || !file_write_all(file_join(arena, cwd, analysis_path), instrumented.analysis, error)) {
        return false;
    }

    Vec arguments_a;
    vec_init(&arguments_a, arena, sizeof(Str));
    push(&arguments_a, STR_LIT("-c"));
    push(&arguments_a, instrumented_path);
    push(&arguments_a, STR_LIT("-o"));
    push(&arguments_a, object);
    ProcessOutput assembled;
    if (!run_tool(arena, gcc, &arguments_a, cwd, &assembled, error)) {
        return false;
    }
    if (assembled.exit_code != 0) {
        Str reason = str_format(arena, "o montador recusou o texto instrumentado: %.*s",
                                STR_PRINT(first_lines(arena, assembled.standard_error, 3)));
        return compile_unrecorded(arena, gcc, &original, cwd, source, object, reason, output,
                                  problems, exit_code, error);
    }
    *output = str_format(arena, "%.*s%.*s", STR_PRINT(*output),
                         STR_PRINT(assembled.standard_output));
    *problems = str_format(arena, "%.*s%.*s", STR_PRINT(*problems),
                           STR_PRINT(assembled.standard_error));
    *exit_code = 0;
    return true;
}

/* ------------------------------------------------------------------ the build */

Str toolchain_timeflow_folder(Arena *arena, Str root) {
    return file_join(arena, root, str_from_cstr(FOLDER_NAME));
}

static Str forward_slashes(Arena *arena, Str path) {
    char *copy = arena_alloc(arena, path.length + 1);
    for (size_t i = 0; i < path.length; i++) {
        copy[i] = path.data[i] == '\\' ? '/' : path.data[i];
    }
    return (Str){ copy, path.length };
}

/* `path` for a CMake command line: forward slashes, quoted when it has a space. */
static Str command_path(Arena *arena, Str path) {
    size_t space;
    Str slashed = forward_slashes(arena, path);
    return str_find(slashed, STR_LIT(" "), &space)
               ? str_format(arena, "\"%.*s\"", STR_PRINT(slashed))
               : slashed;
}

/* Whether the file at `path` holds exactly `text`. */
static bool holds(Arena *arena, Str path, Str text) {
    Str current;
    Error ignored;
    return file_read_all(arena, path, &current, &ignored) && str_equal(current, text);
}

/* Compiles the runtime into build-timeflow/timeflow-runtime/tf_runtime.o, unless the object
   there was compiled from this same runtime (`is_new` false): the object then keeps its
   date, and the programs linked with it are left alone. */
static bool compile_runtime(Arena *arena, const Toolset *toolset, Str folder, Str *object,
                            bool *is_new, Error *error) {
    Str runtime = file_join(arena, folder, str_from_cstr(RUNTIME_FOLDER));
    Str source = file_join(arena, runtime, STR_LIT("tf_runtime.c"));
    Str layout = file_join(arena, runtime, STR_LIT("x64_layout.h"));
    Str source_text = { RUNTIME_SOURCE, sizeof RUNTIME_SOURCE };
    Str layout_text = { RUNTIME_LAYOUT, sizeof RUNTIME_LAYOUT };
    *object = file_join(arena, runtime, STR_LIT("tf_runtime.o"));
    *is_new = !file_exists(*object) || !holds(arena, source, source_text)
              || !holds(arena, layout, layout_text);
    if (!*is_new) {
        return true;
    }
    FileProblem problem;
    (void)file_delete(*object, &problem);
    if (!file_make_folders(runtime, error) || !file_write_all(source, source_text, error)
        || !file_write_all(layout, layout_text, error)) {
        return false;
    }
    toolset_put_on_path(arena, toolset);
    Str arguments[] = { STR_LIT("-O2"), STR_LIT("-c"), STR_LIT("-o"), *object, source };
    ProcessCommand command = {
        .program = toolset->paths[TOOL_GCC],
        .arguments = arguments,
        .argument_count = sizeof arguments / sizeof arguments[0],
        .working_directory = runtime,
    };
    ProcessOutput output;
    if (!process_run(arena, &command, &output, error)) {
        return false;
    }
    if (output.exit_code != 0) {
        error_set(error, "o runtime do TimeFlow nao compilou:\n%.*s",
                  STR_PRINT(output.standard_error));
        return false;
    }
    return true;
}

/* Deletes the programs (.exe) under `folder` (CMakeFiles and the runtime's folder left out):
   the runtime object comes in through the linker options, which the build does not track,
   so a new runtime only gets into a program that has to be linked again. */
static void forget_programs(Arena *arena, Str folder, int depth) {
    Vec entries = file_list_folder(arena, folder);
    for (size_t i = 0; i < entries.count; i++) {
        FileEntry *entry = vec_at(&entries, i);
        Str path = file_join(arena, folder, entry->name);
        if (entry->is_folder) {
            if (depth < 4 && !str_equal(entry->name, STR_LIT("CMakeFiles"))
                && !str_equal(entry->name, str_from_cstr(RUNTIME_FOLDER))) {
                forget_programs(arena, path, depth + 1);
            }
        } else if (str_ends_with(entry->name, STR_LIT(".exe"))) {
            FileProblem problem;
            (void)file_delete(path, &problem);
        }
    }
}

/* The newest .exe in the folder or one level below it (CMakeFiles left out). */
static Str newest_program(Arena *arena, Str folder) {
    Str best = { 0 };
    FileStamp best_stamp = { 0 };
    Vec folders;
    vec_init(&folders, arena, sizeof(Str));
    push(&folders, folder);
    for (size_t f = 0; f < folders.count; f++) {
        Str current = *(Str *)vec_at(&folders, f);
        Vec entries = file_list_folder(arena, current);
        for (size_t i = 0; i < entries.count; i++) {
            FileEntry *entry = vec_at(&entries, i);
            Str path = file_join(arena, current, entry->name);
            if (entry->is_folder) {
                if (f == 0 && !str_equal(entry->name, STR_LIT("CMakeFiles"))
                    && !str_equal(entry->name, str_from_cstr(RUNTIME_FOLDER))) {
                    push(&folders, path);
                }
                continue;
            }
            FileStamp stamp;
            if (str_ends_with(entry->name, STR_LIT(".exe")) && file_stamp(path, &stamp)
                && (best.length == 0 || stamp.write_time > best_stamp.write_time)) {
                best = path;
                best_stamp = stamp;
            }
        }
    }
    return best;
}

/* Whether the instruction map of the built program has the frame marker (`found`): a marker
   on a line with no instruction (a comment, a blank line) instruments nothing. False when
   the map cannot be read. */
static bool find_frame_marker(Arena *arena, Str program, bool *found, Error *error) {
    TfxMap map;
    if (!tfx_map_load(arena, program, &map, error)) {
        return false;
    }
    *found = false;
    for (size_t i = 0; i < map.instructions.count && !*found; i++) {
        const TfxInstruction *instruction = vec_at(&map.instructions, i);
        *found = (instruction->flags & TFX_INSTRUCTION_FRAME) != 0;
    }
    return true;
}

/* Writes the list of the project's C units (unit_key per line, sorted) into the runtime
   folder, in a file named after its content; returns the "--units=FILE " part of the rule. */
static bool write_units(Arena *arena, Str folder, const Vec *units, Str *option, Error *error) {
    Vec keys;
    vec_init(&keys, arena, sizeof(Str));
    for (size_t i = 0; i < units->count; i++) {
        push(&keys, unit_key(arena, *(Str *)vec_at(units, i)));
    }
    glob_sort_paths(&keys);
    StrBuilder text;
    str_builder_init(&text, arena);
    uint64_t hash = 14695981039346656037ull;      /* FNV-1a */
    for (size_t i = 0; i < keys.count; i++) {
        Str key = *(Str *)vec_at(&keys, i);
        str_builder_append(&text, key);
        str_builder_append_char(&text, '\n');
    }
    Str content = str_builder_result(&text);
    for (size_t i = 0; i < content.length; i++) {
        hash = (hash ^ (uint8_t)content.data[i]) * 1099511628211ull;
    }
    Str path = file_join(arena, file_join(arena, folder, str_from_cstr(RUNTIME_FOLDER)),
                         str_format(arena, "c-units-%016llx.txt", (unsigned long long)hash));
    if (!holds(arena, path, content) && !file_write_all(path, content, error)) {
        return false;
    }
    Str value = str_format(arena, "--units=%.*s", STR_PRINT(forward_slashes(arena, path)));
    *option = str_format(arena, "%.*s ", STR_PRINT(command_path(arena, value)));
    return true;
}

bool toolchain_timeflow_build(Arena *arena, const Toolset *toolset, const TimeflowBuild *build,
                              Str *program, Error *error) {
    if (!toolset_is_ready(toolset)) {
        error_set(error, "faltam ferramentas: %.*s (rode 'asmdbg tools install')",
                  STR_PRINT(toolset_missing_text(arena, toolset)));
        return false;
    }
    if (build->frame_file.length > 0 && !file_exists(build->frame_file)) {
        error_set(error, "marcador de frame: arquivo nao encontrado: %.*s",
                  STR_PRINT(build->frame_file));
        return false;
    }
    Str folder = toolchain_timeflow_folder(arena, build->root);
    Str runtime_object;
    bool is_new_runtime;
    if (!compile_runtime(arena, toolset, folder, &runtime_object, &is_new_runtime, error)) {
        return false;
    }
    if (is_new_runtime) {
        forget_programs(arena, folder, 0);
    }
    Str units = { 0 };
    if (build->c_units != nullptr
        && !write_units(arena, folder, build->c_units, &units, error)) {
        return false;
    }
    Str frame = { 0 };
    if (build->frame_file.length > 0) {
        Str value = str_format(arena, "--frame=%.*s:%d",
                               STR_PRINT(forward_slashes(arena, build->frame_file)),
                               build->frame_line);
        frame = str_format(arena, "%.*s ", STR_PRINT(command_path(arena, value)));
    }
    /* a changed rule compiles the objects of an older asmdbg again */
    frame = str_format(arena, "--recorder=%u %.*s", TFX_VERSION, STR_PRINT(frame));
    Str definitions[] = {
        str_format(arena,
                   "-DCMAKE_ASM_NASM_COMPILE_OBJECT=%.*s tf-nasm %.*s<CMAKE_ASM_NASM_COMPILER> "
                   "<DEFINES> <INCLUDES> -f win64 <FLAGS> -o <OBJECT> <SOURCE>",
                   STR_PRINT(command_path(arena, build->asmdbg)), STR_PRINT(frame)),
        str_format(arena,
                   "-DCMAKE_C_COMPILE_OBJECT=%.*s tf-gcc %.*s%.*s<CMAKE_C_COMPILER> <DEFINES> "
                   "<INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>",
                   STR_PRINT(command_path(arena, build->asmdbg)), STR_PRINT(units),
                   STR_PRINT(frame)),
        str_format(arena, "-DCMAKE_EXE_LINKER_FLAGS=%.*s",
                   STR_PRINT(command_path(arena, runtime_object))),
    };
    CmakeProject project = {
        .root = build->root,
        .build_type = STR_LIT("Debug"),
        .rc_wrapper = build->asmdbg,
        .output = build->output,
        .context = build->context,
        .folder = folder,
        .definitions = definitions,
        .definition_count = sizeof definitions / sizeof definitions[0],
    };
    Str built_folder;
    if (!cmake_build(arena, toolset, &project, false, &built_folder, error)) {
        return false;
    }
    *program = newest_program(arena, folder);
    if (program->length == 0) {
        error_set(error, "o build do TimeFlow nao gerou um .exe em %.*s", STR_PRINT(folder));
        return false;
    }
    bool found = true;
    if (build->frame_file.length > 0 && !find_frame_marker(arena, *program, &found, error)) {
        return false;
    }
    if (!found) {
        error_set(error, "marcador de frame %.*s:%d: nenhuma instrucao do programa esta nessa "
                  "linha (escolha uma linha com codigo ou o rotulo do laco)",
                  STR_PRINT(build->frame_file), build->frame_line);
        return false;
    }
    return true;
}
