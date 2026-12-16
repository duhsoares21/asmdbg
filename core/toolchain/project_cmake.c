/*
 * toolchain/project_cmake.c — the CMakeLists.txt of a new project. See project_cmake.h.
 *
 * The text is the Python version's (_cmake and _cmake_sdl in asmdbg/newproject.py). The blocks
 * of each platform are written indented, for the if(WIN32) branches of a project for both
 * systems; a project for one system gets them without the indentation.
 */
#include "toolchain/project_cmake.h"

static const char SDL_MINGW_URL[] =
    "https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/"
    "SDL3-devel-3.4.22-mingw.zip";
static const char SDL_MINGW_SHA256[] =
    "18ae5d4d6fd5ee3d2f1b1333d317f849a3e0ac4dc1c607e2d8adc20a652ad24f";
static const char SDL_SOURCE_URL[] =
    "https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz";
static const char SDL_SOURCE_SHA256[] =
    "60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427";

/* Appends the lines of `block`; outside an if() branch without their first four spaces. */
static void append_block(StrBuilder *text, Str block, bool is_nested) {
    size_t at = 0;
    while (at < block.length) {
        size_t skip = 0;
        while (!is_nested && skip < 4 && at + skip < block.length
               && block.data[at + skip] == ' ') {
            skip += 1;
        }
        size_t end = at + skip;
        while (end < block.length && block.data[end] != '\n') {
            end += 1;
        }
        str_builder_append(text, str_slice(block, at + skip, end));
        str_builder_append_char(text, '\n');
        at = end + 1;
    }
}

static Str sdl_windows(Arena *arena, Str name) {
    return str_format(
        arena,
        "    # SDL3 oficial para MinGW (versao e SHA256 fixos); baixado uma vez por pasta de build\n"
        "    FetchContent_Declare(sdl3_mingw\n"
        "        URL %s\n"
        "        URL_HASH SHA256=%s\n"
        "        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)\n"
        "    FetchContent_MakeAvailable(sdl3_mingw)\n"
        "    find_package(SDL3 REQUIRED CONFIG PATHS \"${sdl3_mingw_SOURCE_DIR}/cmake\""
        " NO_DEFAULT_PATH)\n"
        "    # a DLL vai para a pasta do exe (o programa roda e depura sem mexer no PATH)\n"
        "    add_custom_command(TARGET %.*s POST_BUILD\n"
        "        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3>"
        " $<TARGET_FILE_DIR:%.*s>\n"
        "        VERBATIM)",
        SDL_MINGW_URL, SDL_MINGW_SHA256, STR_PRINT(name), STR_PRINT(name));
}

static Str sdl_linux(Arena *arena) {
    return str_format(
        arena,
        "    # SDL3 do sistema; se nao houver, o fonte oficial (versao e SHA256 fixos)\n"
        "    find_package(SDL3 CONFIG QUIET)\n"
        "    if(NOT SDL3_FOUND)\n"
        "        message(STATUS \"SDL3 nao encontrado no sistema: compilando o fonte oficial\")\n"
        "        FetchContent_Declare(sdl3_src\n"
        "            URL %s\n"
        "            URL_HASH SHA256=%s\n"
        "            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)\n"
        "        set(SDL_SHARED ON CACHE BOOL \"\" FORCE)\n"
        "        set(SDL_TEST_LIBRARY OFF CACHE BOOL \"\" FORCE)\n"
        "        FetchContent_MakeAvailable(sdl3_src)\n"
        "        if(NOT SDL_X11 AND NOT SDL_WAYLAND)\n"
        "            message(WARNING \"SDL3 compilado sem X11 nem Wayland: a janela nao abre."
        " Instale os headers de desenvolvimento (Debian/Ubuntu: libx11-dev libxext-dev"
        " libwayland-dev libxkbcommon-dev; Arch: libx11 wayland libxkbcommon) e apague a pasta"
        " de build.\")\n"
        "        endif()\n"
        "    endif()",
        SDL_SOURCE_URL, SDL_SOURCE_SHA256);
}

static void append_sdl(StrBuilder *text, Arena *arena, const NewProjectOptions *options) {
    Str name = options->name;
    bool has_both = options->has_windows && options->has_linux;
    str_builder_append(text, STR_LIT("# SDL3 (projeto GUI)\ninclude(FetchContent)\n"));
    if (has_both) {
        str_builder_append(text, STR_LIT("if(WIN32)\n"));
    }
    if (options->has_windows) {
        append_block(text, sdl_windows(arena, name), has_both);
    }
    if (has_both) {
        str_builder_append(text, STR_LIT("else()\n"));
    }
    if (options->has_linux) {
        append_block(text, sdl_linux(arena), has_both);
    }
    if (has_both) {
        str_builder_append(text, STR_LIT("endif()\n"));
    }
    str_builder_append_format(text, "target_link_libraries(%.*s PRIVATE SDL3::SDL3)\n\n",
                              STR_PRINT(name));
}

/* What each platform adds; empty in a project without asm, which needs nothing more. */
static Str windows_options(Arena *arena, const NewProjectOptions *options) {
    if (!new_project_has_asm(options)) {
        return (Str){ 0 };
    }
    Str name = options->name;
    Str text = str_format(arena,
                          "    # Windows (MinGW-w64): -DWIN32 para os %%ifdef dos .asm\n"
                          "    target_compile_options(%.*s PRIVATE"
                          " $<$<COMPILE_LANGUAGE:ASM_NASM>:-DWIN32>)",
                          STR_PRINT(name));
    if (new_project_uses_wrapper(options)) {
        text = str_format(arena,
                          "%.*s\n"
                          "    # wrappers SysV: o asm (SysV) chama as funcoes de C pelo sufixo"
                          " _sysv; so no Windows\n"
                          "    target_sources(%.*s PRIVATE"
                          " \"${CMAKE_SOURCE_DIR}/wrapper/wrapper_sysv.c\")",
                          STR_PRINT(text), STR_PRINT(name));
    }
    return text;
}

static Str linux_options(Arena *arena, const NewProjectOptions *options) {
    if (!new_project_has_asm(options)) {
        return (Str){ 0 };
    }
    Str name = options->name;
    return str_format(arena,
                      "    # Linux: DWARF para o gdb; pilha nao executavel tambem para .asm sem a"
                      " secao .note.GNU-stack\n"
                      "    target_compile_options(%.*s PRIVATE $<$<COMPILE_LANGUAGE:ASM_NASM>:-g>"
                      " $<$<COMPILE_LANGUAGE:ASM_NASM>:-Fdwarf>)\n"
                      "    target_link_options(%.*s PRIVATE -Wl,-z,noexecstack)",
                      STR_PRINT(name), STR_PRINT(name));
}

static void append_platforms(StrBuilder *text, Arena *arena, const NewProjectOptions *options) {
    Str windows = windows_options(arena, options);
    Str linux = linux_options(arena, options);
    if (options->has_windows && options->has_linux && windows.length == 0) {
        str_builder_append(text, STR_LIT("if(NOT WIN32 AND NOT (UNIX AND NOT APPLE))\n"
                                         "    message(FATAL_ERROR \"plataforma nao suportada por"
                                         " este projeto (Windows ou Linux)\")\n"
                                         "endif()\n"));
    } else if (options->has_windows && options->has_linux) {
        str_builder_append(text, STR_LIT("if(WIN32)\n"));
        append_block(text, windows, true);
        str_builder_append(text, STR_LIT("elseif(UNIX AND NOT APPLE)\n"));
        append_block(text, linux, true);
        str_builder_append(text, STR_LIT("else()\n"
                                         "    message(FATAL_ERROR \"plataforma nao suportada por"
                                         " este projeto (Windows ou Linux)\")\n"
                                         "endif()\n"));
    } else if (options->has_windows) {
        str_builder_append(text, STR_LIT("if(NOT WIN32)\n"
                                         "    message(FATAL_ERROR \"este projeto foi criado so para"
                                         " Windows\")\n"
                                         "endif()\n"));
        append_block(text, windows, false);
    } else {
        str_builder_append(text, STR_LIT("if(NOT (UNIX AND NOT APPLE))\n"
                                         "    message(FATAL_ERROR \"este projeto foi criado so para"
                                         " Linux\")\n"
                                         "endif()\n"));
        append_block(text, linux, false);
    }
}

Str project_cmake_lists(Arena *arena, const NewProjectOptions *options) {
    Str name = options->name;
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text, "cmake_minimum_required(VERSION %s)\n\n",
                              options->kind == NEW_PROJECT_GUI ? "3.24" : "3.20");
    if (new_project_has_asm(options)) {
        str_builder_append(&text, STR_LIT(
            "# Formato dos objetos do NASM (antes do project(), que habilita a linguagem"
            " ASM_NASM)\n"
            "if(CMAKE_HOST_WIN32)\n"
            "    set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)\n"
            "else()\n"
            "    set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)\n"
            "endif()\n\n"));
        str_builder_append_format(&text, "project(%.*s LANGUAGES C ASM_NASM)\n\n",
                                  STR_PRINT(name));
        str_builder_append(&text, STR_LIT(
            "# Fontes: todo .asm e .c de src/ (arquivo novo entra no build sem editar este"
            " arquivo;\n"
            "# CONFIGURE_DEPENDS refaz a lista a cada build)\n"
            "file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS\n"
            "    \"${CMAKE_SOURCE_DIR}/src/*.asm\"\n"
            "    \"${CMAKE_SOURCE_DIR}/src/*.c\")\n"));
        str_builder_append_format(
            &text,
            "add_executable(%.*s ${PROJECT_SOURCES})\n"
            "# linka pelo gcc mesmo so com .asm: entram a CRT e a libc (main e chamada pela CRT)\n"
            "set_target_properties(%.*s PROPERTIES LINKER_LANGUAGE C)\n\n"
            "# NASM: includes/ no caminho do %%include\n"
            "target_compile_options(%.*s PRIVATE\n"
            "    $<$<COMPILE_LANGUAGE:ASM_NASM>:-I${CMAKE_SOURCE_DIR}/includes/>)\n\n",
            STR_PRINT(name), STR_PRINT(name), STR_PRINT(name));
    } else {
        str_builder_append_format(&text, "project(%.*s LANGUAGES C)\n\n", STR_PRINT(name));
        str_builder_append(&text, STR_LIT(
            "# Fontes: todo .c de src/ (arquivo novo entra no build sem editar este arquivo;\n"
            "# CONFIGURE_DEPENDS refaz a lista a cada build)\n"
            "file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS\n"
            "    \"${CMAKE_SOURCE_DIR}/src/*.c\")\n"));
        str_builder_append_format(&text, "add_executable(%.*s ${PROJECT_SOURCES})\n\n",
                                  STR_PRINT(name));
    }
    if (options->kind == NEW_PROJECT_GUI) {
        append_sdl(&text, arena, options);
    }
    append_platforms(&text, arena, options);
    return str_builder_result(&text);
}
