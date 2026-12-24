/*
 * toolchain/dos_build.c — the NASM (and OMF linker) build of DOS programs. See dos_build.h.
 */
#include "toolchain/dos_build.h"

#include "base/file.h"
#include "base/process.h"
#include "dos/omf.h"

typedef struct {
    ToolchainOutput *write;
    void *context;
} Output;

static void say(Output output, Str line) {
    if (output.write != nullptr) {
        output.write(output.context, line);
    }
}

/* The name of `path` without its last extension (Python's Path.stem). */
static Str stem_of(Str path) {
    Str name = file_name_of(path);
    for (size_t dot = name.length; dot > 1; dot--) {
        if (name.data[dot - 1] == '.') {
            return str_slice(name, 0, dot - 1);
        }
    }
    return name;
}

Str toolchain_dos_output(Arena *arena, const Project *project) {
    if (project->output.length > 0) {
        return project->output;
    }
    if (project->sources.count == 0) {
        return (Str){ 0 };
    }
    Str first = *(Str *)vec_at(&project->sources, 0);
    const char *extension = project->target == PROJECT_DOS_EXE ? ".exe" : ".com";
    return file_join(arena, project->root,
                     str_format(arena, "build\\%.*s%s", STR_PRINT(stem_of(first)), extension));
}

/* The -D and -I of the project, include folders with '/' and a final slash. */
static void push_flags(Arena *arena, const Project *project, Vec *arguments) {
    for (size_t i = 0; i < project->defines.count; i++) {
        *(Str *)vec_push(arguments) = str_format(arena, "-D%.*s",
                                                 STR_PRINT(*(Str *)vec_at(&project->defines, i)));
    }
    for (size_t i = 0; i < project->include_dirs.count; i++) {
        Str folder = str_copy(arena, *(Str *)vec_at(&project->include_dirs, i));
        for (size_t c = 0; c < folder.length; c++) {
            ((char *)folder.data)[c] = folder.data[c] == '\\' ? '/' : folder.data[c];
        }
        while (folder.length > 0 && folder.data[folder.length - 1] == '/') {
            folder.length -= 1;
        }
        *(Str *)vec_push(arguments) = str_format(arena, "-I%.*s/", STR_PRINT(folder));
    }
}

static void delete_file(Str path) {
    FileProblem problem;
    (void)file_delete(path, &problem);
}

/* Runs nasm in the project folder: "nasm ARGS" first, then its non-blank lines (standard
   output, then standard error). */
static bool assemble(Arena *arena, const Project *project, Str nasm, const Vec *arguments,
                     Output output, int *exit_code, Error *error) {
    StrBuilder shown;
    str_builder_init(&shown, arena);
    str_builder_append(&shown, STR_LIT("nasm"));
    for (size_t i = 0; i < arguments->count; i++) {
        str_builder_append_format(&shown, " %.*s", STR_PRINT(*(Str *)vec_at(arguments, i)));
    }
    say(output, str_builder_result(&shown));
    ProcessCommand command = {
        .program = nasm,
        .arguments = arguments->items,
        .argument_count = arguments->count,
        .working_directory = project->root,
    };
    ProcessOutput result;
    if (!process_run(arena, &command, &result, error)) {
        return false;
    }
    Str text = str_format(arena, "%.*s%.*s", STR_PRINT(result.standard_output),
                          STR_PRINT(result.standard_error));
    size_t start = 0;
    for (size_t i = 0; i <= text.length; i++) {
        if (i < text.length && text.data[i] != '\n' && text.data[i] != '\r') {
            continue;
        }
        Str line = str_slice(text, start, i);
        if (i < text.length && text.data[i] == '\r' && i + 1 < text.length
            && text.data[i + 1] == '\n') {
            i += 1;
        }
        start = i + 1;
        if (str_trim(line).length > 0) {
            say(output, line);
        }
    }
    *exit_code = result.exit_code;
    return true;
}

static Str file_size_text(Arena *arena, Str path) {
    FileStamp stamp = { 0 };
    (void)file_stamp(path, &stamp);
    return str_format(arena, "%llu", (unsigned long long)stamp.size);
}

static bool build_com(Arena *arena, const Project *project, Str nasm, Str target,
                      Output output, int *exit_code, Error *error) {
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    *(Str *)vec_push(&arguments) = STR_LIT("-f");
    *(Str *)vec_push(&arguments) = STR_LIT("bin");
    push_flags(arena, project, &arguments);
    *(Str *)vec_push(&arguments) = STR_LIT("-o");
    *(Str *)vec_push(&arguments) = target;
    *(Str *)vec_push(&arguments) = *(Str *)vec_at(&project->sources, 0);
    if (!assemble(arena, project, nasm, &arguments, output, exit_code, error)) {
        return false;
    }
    if (*exit_code != 0) {
        delete_file(target);            /* NASM may leave a partial file */
    } else {
        say(output, str_format(arena, "compilado: %.*s (%.*s bytes)", STR_PRINT(target),
                               STR_PRINT(file_size_text(arena, target))));
    }
    return true;
}

/* build\obj\<stem>.obj next to the program. */
static Str object_path(Arena *arena, Str target, Str source) {
    Str folder = file_join(arena, file_folder_of(target), STR_LIT("obj"));
    return file_join(arena, folder, str_format(arena, "%.*s.obj", STR_PRINT(stem_of(source))));
}

static Str with_map_suffix(Arena *arena, Str target) {
    Str stem = stem_of(target);
    return file_join(arena, file_folder_of(target), str_format(arena, "%.*s.map", STR_PRINT(stem)));
}

static void link_objects(Arena *arena, const Vec *objects, Str target, Output output,
                         int *exit_code) {
    StrBuilder line;
    str_builder_init(&line, arena);
    str_builder_append(&line, STR_LIT("link"));
    for (size_t i = 0; i < objects->count; i++) {
        str_builder_append_format(&line, " %.*s",
                                  STR_PRINT(file_name_of(*(Str *)vec_at(objects, i))));
    }
    Str name = file_name_of(target);
    str_builder_append_format(&line, " -> %.*s (linker OMF do asmdbg)", STR_PRINT(name));
    say(output, str_builder_result(&line));
    DosOmfLink link;
    Error error;
    if (!dos_omf_link_files(arena, objects->items, (int)objects->count, target,
                            with_map_suffix(arena, target), &link, &error)) {
        say(output, str_format(arena, "%.*s: erro de link: %s", STR_PRINT(name), error.message));
        delete_file(target);
        *exit_code = 1;
        return;
    }
    for (size_t i = 0; i < link.warnings.count; i++) {
        say(output, str_format(arena, "%.*s: aviso de link: %.*s", STR_PRINT(name),
                               STR_PRINT(*(Str *)vec_at(&link.warnings, i))));
    }
    say(output, str_format(arena,
                           "compilado: %.*s (%.*s bytes; entrada %04llX:%04llX, pilha "
                           "%04llX:%04llX, %zu relocacoes)",
                           STR_PRINT(target), STR_PRINT(file_size_text(arena, target)),
                           (unsigned long long)link.entry_cs, (unsigned long long)link.entry_ip,
                           (unsigned long long)link.stack_ss, (unsigned long long)link.stack_sp,
                           link.relocations.count));
    *exit_code = 0;
}

static bool build_exe(Arena *arena, const Project *project, Str nasm, Str target,
                      Output output, int *exit_code, Error *error) {
    Vec objects;
    vec_init(&objects, arena, sizeof(Str));
    for (size_t i = 0; i < project->sources.count; i++) {
        Str source = *(Str *)vec_at(&project->sources, i);
        Str object = object_path(arena, target, source);
        if (!file_make_folders(file_folder_of(object), error)) {
            return false;
        }
        Vec arguments;
        vec_init(&arguments, arena, sizeof(Str));
        *(Str *)vec_push(&arguments) = STR_LIT("-f");
        *(Str *)vec_push(&arguments) = STR_LIT("obj");
        push_flags(arena, project, &arguments);
        *(Str *)vec_push(&arguments) = STR_LIT("-o");
        *(Str *)vec_push(&arguments) = object;
        *(Str *)vec_push(&arguments) = source;
        if (!assemble(arena, project, nasm, &arguments, output, exit_code, error)) {
            return false;
        }
        if (*exit_code != 0) {
            delete_file(object);
            delete_file(target);
            return true;
        }
        *(Str *)vec_push(&objects) = object;
    }
    link_objects(arena, &objects, target, output, exit_code);
    return true;
}

/* Everything a build writes. Only these files, not the folder: `output` in asmdbg.toml may
   put the program next to files of the user. */
static void delete_outputs(Arena *arena, const Project *project, Str target) {
    delete_file(target);
    if (project->target != PROJECT_DOS_EXE) {
        return;
    }
    delete_file(with_map_suffix(arena, target));
    for (size_t i = 0; i < project->sources.count; i++) {
        delete_file(object_path(arena, target, *(Str *)vec_at(&project->sources, i)));
    }
}

bool toolchain_dos_build(Arena *arena, const Project *project, Str nasm, bool clean,
                         ToolchainOutput *write, void *context, int *exit_code, Error *error) {
    Output output = { write, context };
    bool is_exe = project->target == PROJECT_DOS_EXE;
    if (project->sources.count == 0) {
        error_set(error, is_exe ? "asmdbg.toml sem 'sources': liste os .asm do programa (o de "
                                  "..start primeiro)"
                                : "asmdbg.toml sem 'sources': o primeiro fonte e o programa .COM");
        return false;
    }
    Str target = toolchain_dos_output(arena, project);
    if (!file_make_folders(file_folder_of(target), error)) {
        return false;
    }
    if (clean) {
        delete_outputs(arena, project, target);
    }
    return is_exe ? build_exe(arena, project, nasm, target, output, exit_code, error)
                  : build_com(arena, project, nasm, target, output, exit_code, error);
}
