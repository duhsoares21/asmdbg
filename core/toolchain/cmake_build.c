/*
 * toolchain/cmake_build.c — CMake configure and build with asmdbg's tools. See
 * cmake_build.h.
 */
#include "toolchain/cmake_build.h"

#include "base/clock.h"
#include "base/file.h"
#include "base/glob.h"
#include "base/map.h"
#include "base/process.h"

static const char RULES_FILE[] = "asmdbg-rules.cmake";

/* A program that has just ended may hold its files for a moment: how often, and how long
   apart, deleting the build folder is tried. */
constexpr int DELETE_ATTEMPTS = 10;
constexpr double DELETE_PAUSE_SECONDS = 0.2;

/* Folders the SDL_ttf sources may sit in, up to two levels below the project, with the
   FreeType sources in its external/ folder (vendored). */
static const char *const VENDORED_SDL_TTF[] = {
    "SDL_ttf/external/freetype/CMakeLists.txt",
    "*/SDL_ttf/external/freetype/CMakeLists.txt",
    "*/*/SDL_ttf/external/freetype/CMakeLists.txt",
    "SDL3_ttf/external/freetype/CMakeLists.txt",
    "*/SDL3_ttf/external/freetype/CMakeLists.txt",
    "*/*/SDL3_ttf/external/freetype/CMakeLists.txt",
};

/* (the usual folder, asmdbg's own when the usual one belongs to other tools). */
static void folder_names(Arena *arena, Str build_type, Str *usual, Str *own) {
    if (str_equal(build_type, STR_LIT("Debug"))) {
        *usual = STR_LIT("cmake-build-debug");
        *own = STR_LIT("cmake-build-asmdbg");
        return;
    }
    Str lower = str_lower(arena, build_type);
    *usual = str_format(arena, "cmake-build-%.*s", STR_PRINT(lower));
    *own = str_format(arena, "cmake-build-asmdbg-%.*s", STR_PRINT(lower));
}

/* The entries of CMakeCache.txt, NAME:TYPE=value, by name. */
static Map read_cache(Arena *arena, Str folder) {
    Map cache;
    map_init(&cache, arena);
    Str text;
    Error ignored;
    if (!file_read_all(arena, file_join(arena, folder, STR_LIT("CMakeCache.txt")), &text,
                       &ignored)) {
        return cache;
    }
    size_t start = 0;
    for (size_t i = 0; i <= text.length; i++) {
        if (i < text.length && text.data[i] != '\n' && text.data[i] != '\r') {
            continue;
        }
        Str line = str_slice(text, start, i);
        start = i + 1;
        size_t equals;
        size_t colon;
        if (line.length == 0 || str_starts_with(line, STR_LIT("#"))
            || str_starts_with(line, STR_LIT("//")) || !str_find(line, STR_LIT("="), &equals)
            || !str_find(str_slice(line, 0, equals), STR_LIT(":"), &colon)) {
            continue;
        }
        Str *value = arena_alloc(arena, sizeof *value);
        *value = str_slice(line, equals + 1, line.length);
        map_put(&cache, str_slice(line, 0, colon), value);
    }
    return cache;
}

static Str cache_get(const Map *cache, const char *name, bool *is_set) {
    Str *value = map_get(cache, str_from_cstr(name));
    *is_set = value != nullptr;
    return value != nullptr ? *value : (Str){ 0 };
}

static bool same_file(Arena *arena, Str a, Str b) {
    return a.length > 0 && b.length > 0
           && file_same_path(file_full_path(arena, a), file_full_path(arena, b));
}

/* Another tool in the folder of `tool` (windres and g++ next to the toolchain's gcc); empty
   when it is not there. */
static Str sibling(Arena *arena, Str tool, const char *name) {
    if (tool.length == 0) {
        return (Str){ 0 };
    }
    Str path = file_join(arena, file_folder_of(tool), str_format(arena, "%s.exe", name));
    return file_exists(path) ? path : (Str){ 0 };
}

/* Whether the folder was configured with these tools (gcc, ninja and nasm the same) and with
   `build_type`. */
static bool matches(Arena *arena, Str folder, const Toolset *toolset, Str build_type) {
    Map cache = read_cache(arena, folder);
    if (cache.entries.count == 0) {
        return false;
    }
    bool is_set;
    Str configured = cache_get(&cache, "CMAKE_BUILD_TYPE", &is_set);
    if (is_set && !str_equal(str_lower(arena, configured), str_lower(arena, build_type))) {
        return false;
    }
    Str gcc = toolset->paths[TOOL_GCC];
    if (!same_file(arena, cache_get(&cache, "CMAKE_C_COMPILER", &is_set), gcc)
        || !same_file(arena, cache_get(&cache, "CMAKE_MAKE_PROGRAM", &is_set),
                      toolset->paths[TOOL_NINJA])) {
        return false;
    }
    Str nasm = cache_get(&cache, "CMAKE_ASM_NASM_COMPILER", &is_set);
    if (is_set && !same_file(arena, nasm, toolset->paths[TOOL_NASM])) {
        return false;
    }
    Str rc = cache_get(&cache, "CMAKE_RC_COMPILER", &is_set);
    Str windres = sibling(arena, gcc, "windres");
    if (!is_set || windres.length == 0) {
        return true;
    }
    Str rules = cache_get(&cache, "CMAKE_USER_MAKE_RULES_OVERRIDE", &is_set);
    return same_file(arena, rc, windres) && str_ends_with(rules, str_from_cstr(RULES_FILE));
}

Str cmake_build_folder(Arena *arena, Str root, const Toolset *toolset, Str build_type,
                       bool *is_configured) {
    Str usual_name;
    Str own_name;
    folder_names(arena, build_type, &usual_name, &own_name);
    Str usual = file_join(arena, root, usual_name);
    Str own = file_join(arena, root, own_name);
    Str ninja_file = STR_LIT("build.ninja");
    if (matches(arena, usual, toolset, build_type)) {
        *is_configured = file_exists(file_join(arena, usual, ninja_file));
        return usual;
    }
    if (matches(arena, own, toolset, build_type)) {
        *is_configured = file_exists(file_join(arena, own, ninja_file));
        return own;
    }
    *is_configured = false;
    return file_exists(file_join(arena, usual, STR_LIT("CMakeCache.txt"))) ? own : usual;
}

bool cmake_has_lists(Arena *arena, Str root) {
    return file_exists(file_join(arena, root, STR_LIT("CMakeLists.txt")));
}

/* `path` with forward slashes, as CMake wants paths in -D values and its own files. */
static Str cmake_path(Arena *arena, Str path) {
    char *copy = arena_alloc(arena, path.length + 1);
    for (size_t i = 0; i < path.length; i++) {
        copy[i] = path.data[i] == '\\' ? '/' : path.data[i];
    }
    return (Str){ copy, path.length };
}

/* The rule that compiles .rc files through `rcwrap` of the asmdbg executable. */
static Str rules_text(Arena *arena, Str rc_wrapper) {
    return str_format(arena,
                      "# gerado pelo asmdbg: recursos .rc compilados pelo rcwrap do asmdbg "
                      "(caminhos com espaco)\n"
                      "set(CMAKE_RC_COMPILE_OBJECT \"\\\"%.*s\\\" rcwrap <CMAKE_RC_COMPILER> "
                      "-O coff <DEFINES> <INCLUDES> <FLAGS> <SOURCE> <OBJECT>\")\n",
                      STR_PRINT(cmake_path(arena, rc_wrapper)));
}

/* Whether the folder's rules file is missing or names another asmdbg executable. */
static bool rules_are_stale(Arena *arena, Str folder, const Toolset *toolset,
                            Str rc_wrapper) {
    if (sibling(arena, toolset->paths[TOOL_GCC], "windres").length == 0) {
        return false;
    }
    Str text;
    Error ignored;
    return !file_read_all(arena, file_join(arena, folder, str_from_cstr(RULES_FILE)), &text,
                          &ignored)
           || !str_equal(text, rules_text(arena, rc_wrapper));
}

static bool has_vendored_sdl_ttf(Arena *arena, Str root) {
    for (size_t i = 0; i < sizeof VENDORED_SDL_TTF / sizeof VENDORED_SDL_TTF[0]; i++) {
        if (glob_files(arena, root, str_from_cstr(VENDORED_SDL_TTF[i])).count > 0) {
            return true;
        }
    }
    return false;
}

/* The -D options beyond the compilers:
   - g++ and windres of the toolchain (the CMakeLists may pin another IDE's), and the .rc rule
     through rcwrap;
   - SDL_ttf with the FreeType sources in its external/ folder: the toolchain has no FreeType
     installed, so the configure uses the ones that came with the project. */
static bool extra_defines(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                          Str folder, Vec *arguments, Error *error) {
    Str gxx = sibling(arena, toolset->paths[TOOL_GCC], "g++");
    if (gxx.length > 0) {
        *(Str *)vec_push(arguments) = str_format(arena, "-DCMAKE_CXX_COMPILER=%.*s",
                                                 STR_PRINT(gxx));
    }
    Str windres = sibling(arena, toolset->paths[TOOL_GCC], "windres");
    if (windres.length > 0) {
        *(Str *)vec_push(arguments) = str_format(arena, "-DCMAKE_RC_COMPILER=%.*s",
                                                 STR_PRINT(windres));
        Str rules = file_join(arena, folder, str_from_cstr(RULES_FILE));
        if (!file_make_folders(folder, error)
            || !file_write_all(rules, rules_text(arena, project->rc_wrapper), error)) {
            return false;
        }
        *(Str *)vec_push(arguments) = str_format(arena, "-DCMAKE_USER_MAKE_RULES_OVERRIDE=%.*s",
                                                 STR_PRINT(rules));
    }
    if (has_vendored_sdl_ttf(arena, project->root)) {
        *(Str *)vec_push(arguments) = STR_LIT("-DSDLTTF_VENDORED=ON");
    }
    return true;
}

/* ------------------------------------------------------------------ running */

static void emit(const CmakeProject *project, Str line) {
    if (project->output != nullptr) {
        project->output(project->context, line);
    }
}

/* Passes one line of output, without the '\r' of a "\r\n" ending. */
static void emit_line(const CmakeProject *project, Str line) {
    while (line.length > 0 && line.data[line.length - 1] == '\r') {
        line.length -= 1;
    }
    emit(project, line);
}

/* Passes every complete line of `pending` from `*start` on, and at the end the unfinished
   last one; keeps the rest for later. */
static void emit_lines(const CmakeProject *project, Str pending, size_t *start, bool is_end) {
    for (size_t i = *start; i < pending.length; i++) {
        if (pending.data[i] == '\n') {
            emit_line(project, str_slice(pending, *start, i));
            *start = i + 1;
        }
    }
    if (is_end && *start < pending.length) {
        emit_line(project, str_slice(pending, *start, pending.length));
        *start = pending.length;
    }
}

/* "> command", each argument with a space quoted, as the Python version shows it. */
static Str command_line(Arena *arena, Str program, const Vec *arguments) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, STR_LIT(">"));
    for (size_t i = 0; i <= arguments->count; i++) {
        Str part = i == 0 ? program : *(Str *)vec_at(arguments, i - 1);
        size_t space;
        bool needs_quotes = str_find(part, STR_LIT(" "), &space);
        str_builder_append_format(&text, needs_quotes ? " \"%.*s\"" : " %.*s", STR_PRINT(part));
    }
    return str_builder_result(&text);
}

/* Runs a tool in the project folder with the toolchain first on PATH, streaming its output;
   the exit code goes to `exit_code`. */
static bool run(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                const Vec *arguments, int *exit_code, Error *error) {
    Str cmake = toolset->paths[TOOL_CMAKE];
    emit(project, command_line(arena, cmake, arguments));
    toolset_put_on_path(arena, toolset);
    ProcessCommand command = {
        .program = cmake,
        .arguments = arguments->items,
        .argument_count = arguments->count,
        .working_directory = project->root,
    };
    Process process;
    if (!process_start(&command, &process, error)) {
        return false;
    }
    StrBuilder pending;
    str_builder_init(&pending, arena);
    size_t start = 0;
    bool ok = true;
    for (;;) {
        char buffer[8192];
        size_t bytes_read;
        ok = process_read(&process, buffer, sizeof buffer, &bytes_read, error);
        if (!ok || bytes_read == 0) {
            break;
        }
        str_builder_append(&pending, (Str){ buffer, bytes_read });
        emit_lines(project, str_builder_result(&pending), &start, false);
    }
    emit_lines(project, str_builder_result(&pending), &start, true);
    ok = process_wait(&process, exit_code, error) && ok;
    process_close(&process);
    return ok;
}

static void push(Vec *arguments, Str argument) {
    *(Str *)vec_push(arguments) = argument;
}

/* ------------------------------------------------------------------ configure and build */

static bool is_known_build_type(Str build_type) {
    return str_equal(build_type, STR_LIT("Debug")) || str_equal(build_type, STR_LIT("Release"));
}

/* Starts asmdbg's own folder over when it was configured with other tools. */
static bool forget_old_configuration(Arena *arena, Str folder, Error *error) {
    FileProblem problem;
    (void)file_delete(file_join(arena, folder, STR_LIT("CMakeCache.txt")), &problem);
    return file_remove_tree(file_join(arena, folder, STR_LIT("CMakeFiles")), error);
}

static bool configure_in(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                         Str folder, Error *error) {
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    push(&arguments, STR_LIT("-S"));
    push(&arguments, project->root);
    push(&arguments, STR_LIT("-B"));
    push(&arguments, folder);
    push(&arguments, STR_LIT("-G"));
    push(&arguments, STR_LIT("Ninja"));
    push(&arguments, str_format(arena, "-DCMAKE_BUILD_TYPE=%.*s", STR_PRINT(project->build_type)));
    push(&arguments, str_format(arena, "-DCMAKE_MAKE_PROGRAM=%.*s",
                                STR_PRINT(toolset->paths[TOOL_NINJA])));
    push(&arguments, str_format(arena, "-DCMAKE_C_COMPILER=%.*s",
                                STR_PRINT(toolset->paths[TOOL_GCC])));
    push(&arguments, str_format(arena, "-DCMAKE_ASM_NASM_COMPILER=%.*s",
                                STR_PRINT(toolset->paths[TOOL_NASM])));
    push(&arguments, STR_LIT("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"));
    if (!extra_defines(arena, toolset, project, folder, &arguments, error)) {
        return false;
    }
    for (size_t i = 0; i < project->definition_count; i++) {
        push(&arguments, project->definitions[i]);
    }
    for (size_t i = 0; i < arguments.count; i++) {
        Str *argument = vec_at(&arguments, i);
        if (str_starts_with(*argument, STR_LIT("-D"))) {
            *argument = cmake_path(arena, *argument);
        }
    }
    int exit_code;
    if (!run(arena, toolset, project, &arguments, &exit_code, error)) {
        return false;
    }
    if (exit_code != 0) {
        error_set(error, "o configure do CMake falhou (veja a saida acima)");
        return false;
    }
    return true;
}

/* What configuring needs: a known configuration, the tools and a CMakeLists.txt. */
static bool can_configure(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                          Error *error) {
    if (!is_known_build_type(project->build_type)) {
        error_set(error, "configuracao desconhecida: %.*s (use Debug ou Release)",
                  STR_PRINT(project->build_type));
        return false;
    }
    if (!toolset_is_ready(toolset)) {
        error_set(error, "faltam ferramentas: %.*s (rode 'asmdbg tools install')",
                  STR_PRINT(toolset_missing_text(arena, toolset)));
        return false;
    }
    if (!cmake_has_lists(arena, project->root)) {
        error_set(error, "%.*s nao tem CMakeLists.txt", STR_PRINT(project->root));
        return false;
    }
    return true;
}

bool cmake_configure(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                     Str *build_folder, Error *error) {
    if (!can_configure(arena, toolset, project, error)) {
        return false;
    }
    if (project->folder.length > 0) {
        *build_folder = project->folder;
        return configure_in(arena, toolset, project, project->folder, error);
    }
    bool is_configured;
    Str folder = cmake_build_folder(arena, project->root, toolset, project->build_type,
                                    &is_configured);
    Str usual_name;
    Str own_name;
    folder_names(arena, project->build_type, &usual_name, &own_name);
    if (!is_configured && str_equal(file_name_of(folder), own_name) && file_is_folder(folder)
        && !forget_old_configuration(arena, folder, error)) {
        return false;
    }
    *build_folder = folder;
    return configure_in(arena, toolset, project, folder, error);
}

/* Deletes the build folder with everything in it. The empty folder itself may stay: a
   terminal or a debugger whose current folder it is keeps Windows from deleting it. */
static bool delete_build_folder(Arena *arena, const CmakeProject *project, Str folder,
                                Error *error) {
    if (!file_is_folder(folder)) {
        return true;
    }
    emit(project, str_format(arena, "apagando a pasta de build: %.*s", STR_PRINT(folder)));
    Error problem;
    for (int attempt = 1; !file_remove_tree(folder, &problem); attempt++) {
        if (file_list_folder(arena, folder).count == 0) {
            break;
        }
        if (attempt == DELETE_ATTEMPTS) {
            error_set(error, "nao consegui apagar a pasta de build (feche o programa que esta "
                      "usando o arquivo): %s", problem.message);
            return false;
        }
        clock_sleep(DELETE_PAUSE_SECONDS);
    }
    return true;
}

/* Deletes the project's build folder and configures it again from nothing. */
static bool start_over(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                       Str folder, Error *error) {
    return can_configure(arena, toolset, project, error)
           && delete_build_folder(arena, project, folder, error)
           && configure_in(arena, toolset, project, folder, error);
}

bool cmake_build(Arena *arena, const Toolset *toolset, const CmakeProject *project, bool clean,
                 Str *build_folder, Error *error) {
    bool is_configured = false;
    Str folder = project->folder.length > 0
                     ? project->folder
                     : cmake_build_folder(arena, project->root, toolset, project->build_type,
                                          &is_configured);
    if (clean) {
        if (!start_over(arena, toolset, project, folder, error)) {
            return false;
        }
    } else if (project->folder.length > 0 || !is_configured
               || rules_are_stale(arena, folder, toolset, project->rc_wrapper)) {
        if (!cmake_configure(arena, toolset, project, &folder, error)) {
            return false;
        }
    }
    *build_folder = folder;
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    push(&arguments, STR_LIT("--build"));
    push(&arguments, folder);
    int exit_code;
    if (!run(arena, toolset, project, &arguments, &exit_code, error)) {
        return false;
    }
    if (exit_code != 0) {
        error_set(error, "o build falhou (veja a saida acima)");
        return false;
    }
    return true;
}
