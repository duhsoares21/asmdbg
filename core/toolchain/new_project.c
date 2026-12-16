/*
 * toolchain/new_project.c — the options of a new project, the list of its files and their
 * creation. See new_project.h.
 *
 * The CMake file and the sources come from toolchain/project_cmake and
 * toolchain/project_sources; this file keeps what decides which files exist, asmdbg.toml and
 * the DOS projects (a fixed sample and settings each).
 */
#include "toolchain/new_project.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/process.h"
#include "toolchain/project_cmake.h"
#include "toolchain/project_sources.h"

NewProjectOptions new_project_defaults(Str name, Str location) {
    return (NewProjectOptions){
        .name = name,
        .location = location,
        .has_windows = true,
        .has_linux = true,
        .language = NEW_PROJECT_MAIN_IN_ASM,
        .kind = NEW_PROJECT_CLI,
        .has_sample = true,
        .has_settings = true,
    };
}

NewProjectKind new_project_kind_from_text(Str text) {
    static const char *const NAMES[] = { "cli", "gui", "com", "exe" };
    static const NewProjectKind KINDS[] = { NEW_PROJECT_CLI, NEW_PROJECT_GUI, NEW_PROJECT_DOS_COM,
                                            NEW_PROJECT_DOS_EXE };
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        if (str_equal(text, str_from_cstr(NAMES[i]))) {
            return KINDS[i];
        }
    }
    return NEW_PROJECT_UNKNOWN_KIND;
}

NewProjectLanguage new_project_main_from_text(Str text) {
    if (str_equal(text, STR_LIT("asm"))) {
        return NEW_PROJECT_MAIN_IN_ASM;
    }
    if (str_equal(text, STR_LIT("c"))) {
        return NEW_PROJECT_MAIN_IN_C;
    }
    return str_equal(text, STR_LIT("only-c")) ? NEW_PROJECT_ONLY_C : NEW_PROJECT_UNKNOWN_LANGUAGE;
}

void new_project_add_platform(NewProjectOptions *options, Str platform) {
    if (str_equal(platform, STR_LIT("windows"))) {
        options->has_windows = true;
    } else if (str_equal(platform, STR_LIT("linux"))) {
        options->has_linux = true;
    } else {
        options->has_unknown_platform = true;
    }
}

bool new_project_is_dos(const NewProjectOptions *options) {
    return options->kind == NEW_PROJECT_DOS_COM || options->kind == NEW_PROJECT_DOS_EXE;
}

bool new_project_has_asm(const NewProjectOptions *options) {
    return options->language != NEW_PROJECT_ONLY_C;
}

bool new_project_uses_wrapper(const NewProjectOptions *options) {
    return options->has_wrapper && options->has_windows && new_project_has_asm(options);
}

bool new_project_uses_platform_inc(const NewProjectOptions *options) {
    return (options->has_platform_inc || options->has_sample) && new_project_has_asm(options);
}

/* ------------------------------------------------------------------ the folder */

/* `path` as Python's PureWindowsPath prints it: backslashes, no empty or "." parts, no final
   slash; a drive ("C:"), a root slash and the two slashes of a network path stay. */
static Str python_path(Arena *arena, Str path) {
    StrBuilder text;
    str_builder_init(&text, arena);
    size_t at = 0;
    if (path.length >= 2 && path.data[1] == ':') {
        str_builder_append(&text, str_slice(path, 0, 2));
        at = 2;
    }
    bool is_separator_first = at < path.length && (path.data[at] == '\\' || path.data[at] == '/');
    bool is_network = at == 0 && path.length >= 2 && is_separator_first
                      && (path.data[1] == '\\' || path.data[1] == '/');
    if (is_network) {
        str_builder_append(&text, STR_LIT("\\\\"));
    } else if (is_separator_first) {
        str_builder_append_char(&text, '\\');
    }
    size_t prefix = text.length;
    while (at < path.length) {
        size_t end = at;
        while (end < path.length && path.data[end] != '\\' && path.data[end] != '/') {
            end += 1;
        }
        Str part = str_slice(path, at, end);
        if (part.length > 0 && !str_equal(part, STR_LIT("."))) {
            if (text.length > prefix) {
                str_builder_append_char(&text, '\\');
            }
            str_builder_append(&text, part);
        }
        at = end + 1;
    }
    return text.length > 0 ? str_builder_result(&text) : STR_LIT(".");
}

Str new_project_root(Arena *arena, const NewProjectOptions *options) {
    if (options->location.length == 0) {
        return python_path(arena, options->name);
    }
    return python_path(arena, str_format(arena, "%.*s\\%.*s", STR_PRINT(options->location),
                                         STR_PRINT(options->name)));
}

/* ------------------------------------------------------------------ validation */

/* The name rule: a letter or '_', then up to 63 letters, digits, '_' or '-'. */
static bool is_valid_name(Str name) {
    if (name.length == 0 || name.length > 64) {
        return false;
    }
    for (size_t i = 0; i < name.length; i++) {
        char c = name.data[i];
        bool is_letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
        bool is_other = (c >= '0' && c <= '9') || c == '-';
        if (!is_letter && (i == 0 || !is_other)) {
            return false;
        }
    }
    return true;
}

static void add_problem(StrBuilder *problems, const char *problem) {
    if (problems->length > 0) {
        str_builder_append(problems, STR_LIT("; "));
    }
    str_builder_append(problems, str_from_cstr(problem));
}

Str new_project_problems(Arena *arena, const NewProjectOptions *options) {
    StrBuilder problems;
    str_builder_init(&problems, arena);
    if (!is_valid_name(options->name)) {
        add_problem(&problems, "nome invalido: use letras, numeros, _ ou - (comecando por letra"
                               " ou _)");
    }
    /* A DOS program has no platform, main in C, wrapper or CMake: those options are ignored. */
    bool has_platforms = options->has_windows || options->has_linux;
    if (!new_project_is_dos(options) && (!has_platforms || options->has_unknown_platform)) {
        add_problem(&problems, "escolha Windows, Linux ou os dois");
    }
    if (options->language == NEW_PROJECT_UNKNOWN_LANGUAGE) {
        add_problem(&problems, "main deve ser em asm ou em C");
    }
    if (options->kind == NEW_PROJECT_UNKNOWN_KIND) {
        add_problem(&problems, "tipo deve ser cli, gui, com ou exe");
    }
    Str root = new_project_root(arena, options);
    if (file_list_folder(arena, root).count > 0) {
        add_problem(&problems, str_to_cstr(arena, str_format(arena,
                                                             "a pasta %.*s ja existe e nao esta"
                                                             " vazia",
                                                             STR_PRINT(root))));
    }
    return str_builder_result(&problems);
}

/* ------------------------------------------------------------------ asmdbg.toml */

static void append_quoted_list(StrBuilder *text, const char *key, const Str *items, size_t count) {
    str_builder_append_format(text, "%s = [", key);
    for (size_t i = 0; i < count; i++) {
        str_builder_append_format(text, "%s\"%.*s\"", i > 0 ? ", " : "", STR_PRINT(items[i]));
    }
    str_builder_append(text, STR_LIT("]\n"));
}

static Str settings(Arena *arena, const NewProjectOptions *options) {
    bool is_windows = options->has_windows;
    bool is_sysv = new_project_uses_wrapper(options);
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text,
                              "# asmdbg.toml - gerado pelo asmdbg (novo projeto); sem ele a UI"
                              " tambem detecta o projeto.\n"
                              "# Descreve o build %s\n",
                              is_windows ? "do Windows (o asmdbg depura no Windows)."
                                         : "do Linux (so analise).");
    if (!new_project_has_asm(options)) {
        str_builder_append(&text, STR_LIT("sources = []\n"
                                          "c_sources = [\"src/**/*.c\"]\n"
                                          "entry_points = [\"main\"]\n"));
        return str_builder_result(&text);
    }
    str_builder_append(&text, STR_LIT("sources = [\"src/**/*.asm\"]\n"
                                      "include_dirs = [\"includes\"]\n"));
    str_builder_append(&text, is_windows ? STR_LIT("defines = [\"WIN32\"]\n")
                                         : STR_LIT("format = \"elf64\"\n"));
    Str c_sources[2];
    size_t c_count = 0;
    if (options->language == NEW_PROJECT_MAIN_IN_C) {
        c_sources[c_count++] = STR_LIT("src/**/*.c");
    }
    if (is_sysv) {
        c_sources[c_count++] = STR_LIT("wrapper/*.c");
    }
    append_quoted_list(&text, "c_sources", c_sources, c_count);
    const char *abi = is_windows ? "win64" : "sysv";
    str_builder_append_format(&text,
                              "entry_points = [\"main\"]\n"
                              "default_abi = \"%s\"                 # externos sem regra\n"
                              "internal_abi = \"%s\"                # funcoes asm do projeto\n",
                              abi, is_sysv ? "sysv" : abi);
    Vec known;
    vec_init(&known, arena, sizeof(Str));
    if (options->has_sample && options->kind == NEW_PROJECT_CLI) {
        *(Str *)vec_push(&known) = STR_LIT("puts");
    } else if (options->has_sample) {
        for (size_t i = 0; i < PROJECT_SDL_FUNCTION_COUNT; i++) {
            *(Str *)vec_push(&known) = str_from_cstr(PROJECT_SDL_FUNCTIONS[i].name);
        }
    }
    append_quoted_list(&text, "known_externs", known.items, known.count);
    if (is_sysv) {
        str_builder_append_format(&text,
                                  "\n[[abi_rule]]                         # main e chamada pela"
                                  " CRT na ABI da plataforma\n"
                                  "match = \"main\"\n"
                                  "abi = \"%s\"\n\n"
                                  "[[abi_rule]]                         # wrappers SysV\n"
                                  "match = \"*_sysv\"\n"
                                  "abi = \"sysv\"\n",
                                  abi);
    }
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ DOS (16 bits) */

static const char COM_SAMPLE[] = "bits 16\n"
                                 "org 100h\n"
                                 "\n"
                                 "section .text\n"
                                 "\n"
                                 "start:\n"
                                 "    mov ah, 09h\n"
                                 "    mov dx, msg\n"
                                 "    int 21h\n"
                                 "\n"
                                 "    mov ax, 4C00h\n"
                                 "    int 21h\n"
                                 "\n"
                                 "section .data\n"
                                 "\n"
                                 "msg: db \"Ola do DOS!\", 13, 10, \"$\"\n";

static const char EXE_SAMPLE[] =
    "bits 16\n"
    "\n"
    "segment code\n"
    "\n"
    "..start:                            ; ponto de entrada do .EXE (o DOS entra com DS = ES ="
    " PSP)\n"
    "    mov ax, data\n"
    "    mov ds, ax                      ; DS = segmento dos dados\n"
    "\n"
    "    mov ah, 09h\n"
    "    mov dx, msg\n"
    "    int 21h\n"
    "\n"
    "    mov ax, 4C00h\n"
    "    int 21h\n"
    "\n"
    "segment data\n"
    "\n"
    "msg: db \"Ola do DOS (.EXE)!\", 13, 10, \"$\"\n"
    "\n"
    "segment stack stack                 ; pilha: o linker poe SS:SP no fim deste segmento\n"
    "    resb 256\n";

static Str dos_settings(Arena *arena, const NewProjectOptions *options) {
    Str name = options->name;
    if (options->kind == NEW_PROJECT_DOS_EXE) {
        return str_format(
            arena,
            "# asmdbg.toml - gerado pelo asmdbg (novo projeto DOS .EXE).\n"
            "# target = \"exe\": cada fonte de 'sources' e montado com nasm -f obj e o linker do"
            " asmdbg gera o .EXE\n"
            "# (MZ) em 'output', com um .map ao lado. O programa comeca no label ..start."
            " Executar roda e depura o\n"
            "# .EXE no emulador 8086 do asmdbg; a analise roda as regras de DOS (DOS001-DOS006) e"
            " as que nao\n"
            "# dependem de arquitetura.\n"
            "target = \"exe\"\n"
            "sources = [\"src/main.asm\"]            # outros .asm entram aqui (global/extern"
            " entre eles)\n"
            "include_dirs = [\"src\"]\n"
            "output = \"build/%.*s.exe\"\n"
            "entry_points = [\"..start\"]\n",
            STR_PRINT(name));
    }
    return str_format(
        arena,
        "# asmdbg.toml - gerado pelo asmdbg (novo projeto DOS .COM).\n"
        "# target = \"com\": o asmdbg so monta (nasm -f bin) o primeiro fonte de 'sources' em"
        " 'output';\n"
        "# Executar roda e depura o .COM no emulador 8086 do asmdbg; a analise roda as regras de"
        " DOS (DOS001-DOS006)\n"
        "# e as que nao dependem de arquitetura.\n"
        "target = \"com\"\n"
        "format = \"bin\"\n"
        "sources = [\"src/main.asm\"]\n"
        "include_dirs = [\"src\"]                # %%include \"x.inc\" com o .inc ao lado do"
        " main.asm\n"
        "output = \"build/%.*s.com\"\n"
        "entry_points = [\"start\"]\n",
        STR_PRINT(name));
}

/* ------------------------------------------------------------------ the files */

static void add_file(Vec *files, Str path, Str text) {
    NewProjectFile *file = vec_push(files);
    file->path = path;
    file->text = text;
}

static void add_dos_files(Arena *arena, Vec *files, const NewProjectOptions *options) {
    Str sample = options->kind == NEW_PROJECT_DOS_EXE ? STR_LIT(EXE_SAMPLE) : STR_LIT(COM_SAMPLE);
    add_file(files, STR_LIT(".gitignore"), STR_LIT("build/\n"));
    add_file(files, STR_LIT("src/main.asm"), options->has_sample ? sample : (Str){ 0 });
    add_file(files, STR_LIT("asmdbg.toml"), dos_settings(arena, options));
}

/* The sources: the sample, or empty files already in the build (with platform.inc, the asm
   file has only the %include). */
static void add_sources(Arena *arena, Vec *files, const NewProjectOptions *options) {
    Str main_c = STR_LIT("src/main.c");
    bool is_sample = options->has_sample;
    if (!new_project_has_asm(options)) {
        add_file(files, main_c, is_sample ? project_sample_main_c(arena, options) : (Str){ 0 });
        return;
    }
    bool is_main_in_c = options->language == NEW_PROJECT_MAIN_IN_C;
    Str asm_path = is_main_in_c ? str_format(arena, "src/%.*s.asm", STR_PRINT(options->name))
                                : STR_LIT("src/main.asm");
    Str blank_asm = new_project_uses_platform_inc(options) ? STR_LIT("%include \"platform.inc\"\n")
                                                          : (Str){ 0 };
    add_file(files, asm_path, is_sample ? project_sample_asm(arena, options) : blank_asm);
    if (is_main_in_c) {
        add_file(files, main_c, is_sample ? project_sample_main_c(arena, options) : (Str){ 0 });
    }
    if (new_project_uses_wrapper(options)) {
        add_file(files, STR_LIT("wrapper/wrapper_sysv.c"),
                 is_sample ? project_sample_wrapper(arena, options) : (Str){ 0 });
    }
    if (is_sample && options->kind == NEW_PROJECT_GUI) {
        add_file(files, STR_LIT("includes/sdl.inc"), project_sdl_inc(arena, options));
    }
}

Vec new_project_files(Arena *arena, const NewProjectOptions *options) {
    Vec files;
    vec_init(&files, arena, sizeof(NewProjectFile));
    if (new_project_is_dos(options)) {
        add_dos_files(arena, &files, options);
        return files;
    }
    add_file(&files, STR_LIT("CMakeLists.txt"), project_cmake_lists(arena, options));
    add_file(&files, STR_LIT(".gitignore"), STR_LIT("cmake-build-*/\nbuild-*/\n"));
    if (new_project_uses_platform_inc(options)) {
        add_file(&files, STR_LIT("includes/platform.inc"), project_platform_inc(arena, options));
    }
    add_sources(arena, &files, options);
    if (options->has_settings) {
        add_file(&files, STR_LIT("asmdbg.toml"), settings(arena, options));
    }
    return files;
}

/* ------------------------------------------------------------------ creation */

static int compare_paths(const void *a, const void *b) {
    Str left = *(const Str *)a;
    Str right = *(const Str *)b;
    int order = memcmp(left.data, right.data, left.length < right.length ? left.length
                                                                         : right.length);
    return order != 0 ? order : (left.length > right.length) - (left.length < right.length);
}

static Str windows_slashes(Arena *arena, Str path) {
    char *copy = arena_alloc(arena, path.length + 1);
    for (size_t i = 0; i < path.length; i++) {
        copy[i] = path.data[i] == '/' ? '\\' : path.data[i];
    }
    return (Str){ copy, path.length };
}

static bool write_files(Arena *arena, Str root, const Vec *files, Error *error) {
    if (!file_make_folders(root, error)) {
        return false;
    }
    for (size_t i = 0; i < files->count; i++) {
        const NewProjectFile *file = vec_at(files, i);
        Str path = file_join(arena, root, windows_slashes(arena, file->path));
        if (!file_make_folders(file_folder_of(path), error)
            || !file_write_all(path, file->text, error)) {
            return false;
        }
    }
    return true;
}

static Str git_init(Arena *arena, Str root) {
    Str git;
    if (!process_find_program(arena, STR_LIT("git"), &git)) {
        return STR_LIT("git nao encontrado: o repositorio nao foi criado");
    }
    Str arguments[] = { STR_LIT("init"), STR_LIT("-q"), root };
    ProcessCommand command = { .program = git, .arguments = arguments, .argument_count = 3 };
    ProcessOutput output;
    Error error;
    if (!process_run(arena, &command, &output, &error)) {
        return str_format(arena, "git init falhou: %s", error.message);
    }
    if (output.exit_code == 0) {
        return STR_LIT("repositorio git criado");
    }
    Str said = output.standard_error.length > 0 ? output.standard_error : output.standard_output;
    return str_format(arena, "git init falhou: %.*s", STR_PRINT(str_trim(said)));
}

bool new_project_create(Arena *arena, const NewProjectOptions *options, NewProjectResult *result,
                        Error *error) {
    Str problems = new_project_problems(arena, options);
    if (problems.length > 0) {
        error_set(error, "%.*s", STR_PRINT(problems));
        return false;
    }
    Str root = new_project_root(arena, options);
    Vec files = new_project_files(arena, options);
    if (!write_files(arena, root, &files, error)) {
        return false;
    }
    *result = (NewProjectResult){ .root = root };
    vec_init(&result->files, arena, sizeof(Str));
    vec_init(&result->notes, arena, sizeof(Str));
    for (size_t i = 0; i < files.count; i++) {
        *(Str *)vec_push(&result->files) = ((const NewProjectFile *)vec_at(&files, i))->path;
    }
    qsort(result->files.items, result->files.count, sizeof(Str), compare_paths);
    if (options->has_git) {
        Str note = git_init(arena, root);
        *(Str *)vec_push(&result->notes) = note;
    }
    bool opens_c = options->language != NEW_PROJECT_MAIN_IN_ASM && !new_project_is_dos(options);
    Str main_file = opens_c ? STR_LIT("src\\main.c") : STR_LIT("src\\main.asm");
    result->main = file_join(arena, root, main_file);
    return true;
}
