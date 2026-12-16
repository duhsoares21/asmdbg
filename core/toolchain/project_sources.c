/*
 * toolchain/project_sources.c — the sources of a new project. See project_sources.h.
 *
 * The text is the Python version's (asmdbg/newproject.py: _platform_inc, _asm_file, _gui_asm,
 * _sdl_inc, _main_c, _wrapper_c, _gui_wrapper_c). The samples of a project without asm are
 * C only and have no Python counterpart.
 */
#include "toolchain/project_sources.h"

const ProjectSdlFunction PROJECT_SDL_FUNCTIONS[] = {
    { "bool", "SDL_Init", "SDL_InitFlags flags", "flags" },
    { "bool", "SDL_CreateWindowAndRenderer",
      "const char *title, int width, int height, SDL_WindowFlags window_flags,"
      " SDL_Window **window, SDL_Renderer **renderer",
      "title, width, height, window_flags, window, renderer" },
    { "bool", "SDL_PollEvent", "SDL_Event *event", "event" },
    { "bool", "SDL_SetRenderDrawColor",
      "SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a", "renderer, r, g, b, a" },
    { "bool", "SDL_RenderClear", "SDL_Renderer *renderer", "renderer" },
    { "bool", "SDL_RenderPresent", "SDL_Renderer *renderer", "renderer" },
    { "void", "SDL_Delay", "Uint32 ms", "ms" },
    { "void", "SDL_DestroyRenderer", "SDL_Renderer *renderer", "renderer" },
    { "void", "SDL_DestroyWindow", "SDL_Window *window", "window" },
    { "void", "SDL_Quit", "void", "" },
};
const size_t PROJECT_SDL_FUNCTION_COUNT =
    sizeof PROJECT_SDL_FUNCTIONS / sizeof PROJECT_SDL_FUNCTIONS[0];

static const char SYSV_DEFINE[] = "#ifdef _WIN32\n"
                                  "#define SYSV __attribute__((sysv_abi))\n"
                                  "#else\n"
                                  "#define SYSV\n"
                                  "#endif\n";

static bool is_main_in_asm(const NewProjectOptions *options) {
    return options->language == NEW_PROJECT_MAIN_IN_ASM;
}

static const char *asm_function(const NewProjectOptions *options) {
    return is_main_in_asm(options) ? "main" : "asm_main";
}

/* ------------------------------------------------------------------ platform.inc */

static void append_wrapper_externs(StrBuilder *text, const NewProjectOptions *options) {
    str_builder_append(text, STR_LIT(
        "; ABI do codigo asm: SysV nos dois sistemas (rdi, rsi, rdx, rcx, r8, r9; sem shadow"
        " space).\n"
        "; No Windows as funcoes de C sao chamadas pelos wrappers de wrapper/wrapper_sysv.c"
        " (sufixo\n"
        "; _sysv): declare aqui o extern e o %define de cada funcao nova, nos dois ramos.\n"
        "%ifdef WIN32\n"));
    if (!options->has_sample) {
        str_builder_append(text, STR_LIT("    ; exemplo: extern puts_sysv\n"
                                         "    ;          %define puts puts_sysv\n"
                                         "%else\n"
                                         "    ; exemplo: extern puts\n"));
    } else if (options->kind == NEW_PROJECT_GUI) {
        str_builder_append(text, STR_LIT("    ; funcoes do SDL: includes/sdl.inc\n"
                                         "%else\n"
                                         "    ; funcoes do SDL: includes/sdl.inc\n"));
    } else {
        str_builder_append(text, STR_LIT("    extern puts_sysv\n"
                                         "    %define puts puts_sysv\n"
                                         "%else\n"
                                         "    extern puts\n"));
    }
    str_builder_append(text, STR_LIT("%endif\n\n"));
}

/* SYSV_BRIDGE_ENTER/LEAVE: on Windows rdi, rsi and xmm6-xmm15 are saved (Win64 callers count
   on them, SysV code may change them), 10 xmm registers of 16 bytes at [rsp+0..144]. */
static void append_bridge(StrBuilder *text) {
    str_builder_append(text, STR_LIT(
        "; main e chamada pela CRT na ABI da plataforma. No Windows (Win64) o chamado preserva"
        " rdi, rsi\n"
        "; e xmm6-xmm15, que no SysV sao livres: a ponte guarda esses registradores e deixa rsp\n"
        "; alinhado em 16 para os calls SysV. No Linux so alinha.\n"
        "%ifdef WIN32\n"
        "%macro SYSV_BRIDGE_ENTER 0\n"
        "    push rdi\n"
        "    push rsi\n"
        "    sub rsp, 168                    ; 160 para xmm6-xmm15 + 8 de alinhamento\n"));
    for (int i = 0; i < 10; i++) {
        str_builder_append_format(text, "    movdqa [rsp+%d], xmm%d\n", 16 * i, 6 + i);
    }
    str_builder_append(text, STR_LIT("%endmacro\n"
                                     "%macro SYSV_BRIDGE_LEAVE 0\n"));
    for (int i = 0; i < 10; i++) {
        str_builder_append_format(text, "    movdqa xmm%d, [rsp+%d]\n", 6 + i, 16 * i);
    }
    str_builder_append(text, STR_LIT(
        "    add rsp, 168\n"
        "    pop rsi\n"
        "    pop rdi\n"
        "%endmacro\n"
        "%else\n"
        "%macro SYSV_BRIDGE_ENTER 0\n"
        "    sub rsp, 8                      ; alinha rsp em 16 para os calls\n"
        "%endmacro\n"
        "%macro SYSV_BRIDGE_LEAVE 0\n"
        "    add rsp, 8\n"
        "%endmacro\n"
        "%endif\n\n"));
}

/* The %ifdef that opens the Linux branch: %else after a Windows branch, else its own. */
static Str linux_branch(const NewProjectOptions *options) {
    return options->has_windows ? STR_LIT("%else\n") : STR_LIT("%ifndef WIN32\n");
}

static void append_platform_abi(StrBuilder *text, const NewProjectOptions *options) {
    str_builder_append(text, STR_LIT(
        "; ABI do codigo asm: a da plataforma. Os registradores dos 4 primeiros argumentos e o\n"
        "; shadow space ficam nestas macros, para o mesmo codigo servir nos dois sistemas.\n"));
    if (options->has_windows) {
        str_builder_append(text, STR_LIT(
            "%ifdef WIN32\n"
            "    ; Win64: argumentos em rcx, rdx, r8, r9; 32 bytes de shadow space antes de cada"
            " call\n"
            "    %define ARG1 rcx\n"
            "    %define ARG2 rdx\n"
            "    %define ARG3 r8\n"
            "    %define ARG4 r9\n"
            "    %define SHADOW 32\n"));
    }
    if (options->has_linux) {
        str_builder_append(text, linux_branch(options));
        str_builder_append(text, STR_LIT(
            "    ; SysV: argumentos em rdi, rsi, rdx, rcx (r8, r9); sem shadow space\n"
            "    %define ARG1 rdi\n"
            "    %define ARG2 rsi\n"
            "    %define ARG3 rdx\n"
            "    %define ARG4 rcx\n"
            "    %define SHADOW 0\n"));
    }
    str_builder_append(text, STR_LIT("%endif\n\n"));
    if (options->kind == NEW_PROJECT_GUI) {
        str_builder_append(text, STR_LIT(
            "; argumentos 5 e 6: na pilha acima do shadow space (Win64) ou em r8/r9 (SysV)\n"));
        if (options->has_windows) {
            str_builder_append(text, STR_LIT("%ifdef WIN32\n"
                                             "%macro SET_ARG5 1\n"
                                             "    mov qword [rsp+32], %1\n"
                                             "%endmacro\n"
                                             "%macro SET_ARG6 1\n"
                                             "    mov qword [rsp+40], %1\n"
                                             "%endmacro\n"));
        }
        if (options->has_linux) {
            str_builder_append(text, linux_branch(options));
            str_builder_append(text, STR_LIT("%macro SET_ARG5 1\n"
                                             "    mov r8, %1\n"
                                             "%endmacro\n"
                                             "%macro SET_ARG6 1\n"
                                             "    mov r9, %1\n"
                                             "%endmacro\n"));
        }
        str_builder_append(text, STR_LIT("%endif\n\n"));
    }
    if (options->has_sample && options->kind == NEW_PROJECT_CLI) {
        str_builder_append(text, STR_LIT("extern puts\n\n"));
    }
}

Str project_platform_inc(Arena *arena, const NewProjectOptions *options) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, STR_LIT(
        "; platform.inc - gerado pelo asmdbg (novo projeto). O que muda entre os sistemas fica"
        " aqui;\n"
        "; todo .asm do projeto inclui este arquivo antes de qualquer secao.\n"
        "%ifndef PLATFORM_INC\n"
        "%define PLATFORM_INC\n"
        "\n"
        "bits 64\n"
        "default rel                         ; [label] relativo ao RIP (obrigatorio em PIE e no"
        " Windows x64)\n"
        "\n"));
    if (options->has_linux) {
        str_builder_append(&text, STR_LIT(
            "%ifndef WIN32\n"
            "    ; Linux: pilha nao executavel (sem esta secao o ld avisa \"missing"
            " .note.GNU-stack\")\n"
            "    section .note.GNU-stack noalloc noexec nowrite progbits\n"
            "    ; PIE (padrao do gcc): funcao de biblioteca compartilhada e chamada pela PLT\n"
            "    %define EXTCALL(f) f wrt ..plt\n"
            "%else\n"
            "    %define EXTCALL(f) f\n"
            "%endif\n"));
    } else {
        str_builder_append(&text, STR_LIT(
            "%define EXTCALL(f) f                 ; Windows: o linker resolve pela biblioteca de"
            " importacao\n"));
    }
    str_builder_append_char(&text, '\n');
    if (new_project_uses_wrapper(options)) {
        append_wrapper_externs(&text, options);
        if (is_main_in_asm(options)) {
            append_bridge(&text);
        }
    } else {
        append_platform_abi(&text, options);
    }
    str_builder_append(&text, STR_LIT("%endif\n"));
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ the asm samples */

static Str cli_sample_asm(Arena *arena, const NewProjectOptions *options) {
    const char *function = asm_function(options);
    bool is_sysv = new_project_uses_wrapper(options);
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text,
                              "%%include \"platform.inc\"\n\n"
                              "global %s\n\n"
                              "section .data\n"
                              "msg: db \"Ola do asm!\", 0\n\n"
                              "section .text\n\n",
                              function);
    if (is_main_in_asm(options)) {
        str_builder_append(&text, STR_LIT("; main: chamada pela CRT na ABI da plataforma\n"));
    } else {
        str_builder_append_format(&text, "; asm_main: chamada pelo main.c (ABI %s)\n",
                                  is_sysv ? "SysV" : "da plataforma");
    }
    str_builder_append_format(&text, "%s:\n", function);
    if (is_sysv && is_main_in_asm(options)) {
        str_builder_append(&text, STR_LIT("    SYSV_BRIDGE_ENTER\n"
                                          "    lea rdi, [rel msg]\n"
                                          "    call EXTCALL(puts)\n"
                                          "    xor eax, eax\n"
                                          "    SYSV_BRIDGE_LEAVE\n"
                                          "    ret\n"));
    } else if (is_sysv) {
        str_builder_append(&text, STR_LIT(
            "    sub rsp, 8                      ; entra com rsp = 8 mod 16: alinha para o call\n"
            "    lea rdi, [rel msg]\n"
            "    call EXTCALL(puts)\n"
            "    xor eax, eax\n"
            "    add rsp, 8\n"
            "    ret\n"));
    } else {
        str_builder_append(&text, STR_LIT(
            "    sub rsp, SHADOW + 8             ; shadow space (Win64) + alinhamento de 16 no"
            " call\n"
            "    lea ARG1, [rel msg]\n"
            "    call EXTCALL(puts)\n"
            "    xor eax, eax\n"
            "    add rsp, SHADOW + 8\n"
            "    ret\n"));
    }
    return str_builder_result(&text);
}

/* How the GUI sample passes arguments: registers (SysV with the wrapper) or the macros of
   platform.inc, and what surrounds the body of the function. */
typedef struct {
    const char *arg[4];
    const char *set_arg5;       /* a format with the value */
    const char *set_arg6;
    const char *enter;
    const char *leave;
    const char *comment;
} GuiCalls;

static GuiCalls gui_calls(Arena *arena, const NewProjectOptions *options) {
    if (!new_project_uses_wrapper(options)) {
        Str comment = str_format(arena, "; %s: ABI da plataforma (Win64 no Windows, SysV no Linux)",
                                 asm_function(options));
        return (GuiCalls){
            .arg = { "ARG1", "ARG2", "ARG3", "ARG4" },
            .set_arg5 = "    SET_ARG5 %s\n",
            .set_arg6 = "    SET_ARG6 %s\n",
            .enter = "    sub rsp, SHADOW + 24            ; shadow space (Win64) + argumentos 5 e"
                     " 6 + alinhamento de 16\n",
            .leave = "    add rsp, SHADOW + 24\n",
            .comment = str_to_cstr(arena, comment),
        };
    }
    GuiCalls calls = {
        .arg = { "rdi", "rsi", "rdx", "rcx" },
        .set_arg5 = "    mov r8, %s\n",
        .set_arg6 = "    mov r9, %s\n",
    };
    if (is_main_in_asm(options)) {
        calls.enter = "    SYSV_BRIDGE_ENTER\n";
        calls.leave = "    SYSV_BRIDGE_LEAVE\n";
        calls.comment = "; main: chamada pela CRT na ABI da plataforma (a ponte guarda o que a"
                        " Win64 manda preservar)";
    } else {
        calls.enter = "    sub rsp, 8                      ; entra com rsp = 8 mod 16: alinha para"
                      " os calls\n";
        calls.leave = "    add rsp, 8\n";
        calls.comment = "; asm_main: chamada pelo main.c em SysV";
    }
    return calls;
}

static Str gui_sample_asm(Arena *arena, const NewProjectOptions *options) {
    const char *function = asm_function(options);
    GuiCalls calls = gui_calls(arena, options);
    const char *const *a = calls.arg;
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text,
                              "%%include \"platform.inc\"\n"
                              "%%include \"sdl.inc\"\n\n"
                              "global %s\n\n",
                              function);
    str_builder_append(&text, STR_LIT("section .data\n"
                                      "title: db \"asmdbg + SDL3\", 0\n\n"
                                      "section .bss\n"
                                      "window:   resq 1\n"
                                      "renderer: resq 1\n"
                                      "event:    resb SDL_EVENT_SIZE\n\n"
                                      "section .text\n\n"));
    str_builder_append_format(&text, "%s\n%s:\n%s", calls.comment, function, calls.enter);

    str_builder_append_format(&text,
                              "    mov %s, SDL_INIT_VIDEO\n"
                              "    call EXTCALL(SDL_Init)\n"
                              "    test al, al\n"
                              "    jz .fail\n\n"
                              "    lea %s, [rel title]\n"
                              "    mov %s, 800\n"
                              "    mov %s, 600\n"
                              "    xor %s, %s                    ; SDL_WindowFlags\n"
                              "    lea rax, [rel window]\n",
                              a[0], a[0], a[1], a[2], a[3], a[3]);
    str_builder_append_format(&text, calls.set_arg5, "rax");
    str_builder_append(&text, STR_LIT("    lea rax, [rel renderer]\n"));
    str_builder_append_format(&text, calls.set_arg6, "rax");
    str_builder_append_format(&text,
                              "    call EXTCALL(SDL_CreateWindowAndRenderer)\n"
                              "    test al, al\n"
                              "    jz .quit\n\n"
                              ".loop:\n"
                              "    lea %s, [rel event]\n"
                              "    call EXTCALL(SDL_PollEvent)\n"
                              "    test al, al\n"
                              "    jz .draw\n"
                              "    cmp dword [rel event], SDL_EVENT_QUIT  ; SDL_Event.type\n"
                              "    je .done\n"
                              "    jmp .loop\n\n"
                              ".draw:\n"
                              "    mov %s, [rel renderer]\n"
                              "    mov %s, 20\n"
                              "    mov %s, 12\n"
                              "    mov %s, 40\n",
                              a[0], a[0], a[1], a[2], a[3]);
    str_builder_append_format(&text, calls.set_arg5, "255");
    str_builder_append_format(&text,
                              "    call EXTCALL(SDL_SetRenderDrawColor)\n"
                              "    mov %s, [rel renderer]\n"
                              "    call EXTCALL(SDL_RenderClear)\n"
                              "    mov %s, [rel renderer]\n"
                              "    call EXTCALL(SDL_RenderPresent)\n"
                              "    mov %s, 16\n"
                              "    call EXTCALL(SDL_Delay)\n"
                              "    jmp .loop\n\n"
                              ".done:\n"
                              "    mov %s, [rel renderer]\n"
                              "    call EXTCALL(SDL_DestroyRenderer)\n"
                              "    mov %s, [rel window]\n"
                              "    call EXTCALL(SDL_DestroyWindow)\n"
                              ".quit:\n"
                              "    call EXTCALL(SDL_Quit)\n"
                              "    xor eax, eax\n"
                              "%s"
                              "    ret\n\n"
                              ".fail:\n"
                              "    mov eax, 1\n"
                              "%s"
                              "    ret\n",
                              a[0], a[0], a[0], a[0], a[0], calls.leave, calls.leave);
    return str_builder_result(&text);
}

Str project_sample_asm(Arena *arena, const NewProjectOptions *options) {
    return options->kind == NEW_PROJECT_GUI ? gui_sample_asm(arena, options)
                                            : cli_sample_asm(arena, options);
}

/* ------------------------------------------------------------------ the C samples */

/* The GUI sample without asm: the asm sample's loop, written in C. */
static const char GUI_SAMPLE_C[] =
    "#include <SDL3/SDL.h>\n"
    "\n"
    "int main(void)\n"
    "{\n"
    "    SDL_Window *window = NULL;\n"
    "    SDL_Renderer *renderer = NULL;\n"
    "    if (!SDL_Init(SDL_INIT_VIDEO)) {\n"
    "        return 1;\n"
    "    }\n"
    "    if (SDL_CreateWindowAndRenderer(\"asmdbg + SDL3\", 800, 600, 0, &window, &renderer)) {\n"
    "        bool running = true;\n"
    "        while (running) {\n"
    "            SDL_Event event;\n"
    "            while (SDL_PollEvent(&event)) {\n"
    "                if (event.type == SDL_EVENT_QUIT) {\n"
    "                    running = false;\n"
    "                }\n"
    "            }\n"
    "            SDL_SetRenderDrawColor(renderer, 20, 12, 40, 255);\n"
    "            SDL_RenderClear(renderer);\n"
    "            SDL_RenderPresent(renderer);\n"
    "            SDL_Delay(16);\n"
    "        }\n"
    "        SDL_DestroyRenderer(renderer);\n"
    "        SDL_DestroyWindow(window);\n"
    "    }\n"
    "    SDL_Quit();\n"
    "    return 0;\n"
    "}\n";

static const char CLI_SAMPLE_C[] = "#include <stdio.h>\n"
                                   "\n"
                                   "int main(void)\n"
                                   "{\n"
                                   "    puts(\"Ola do C!\");\n"
                                   "    return 0;\n"
                                   "}\n";

Str project_sample_main_c(Arena *arena, const NewProjectOptions *options) {
    if (!new_project_has_asm(options)) {
        return options->kind == NEW_PROJECT_GUI ? STR_LIT(GUI_SAMPLE_C) : STR_LIT(CLI_SAMPLE_C);
    }
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text, "/* main em C: chama a parte em asm (src/%.*s.asm). */\n\n",
                              STR_PRINT(options->name));
    if (new_project_uses_wrapper(options)) {
        str_builder_append(&text, STR_LIT("/* o asm usa SysV nos dois sistemas: no Windows a"
                                          " chamada precisa do atributo */\n"));
        str_builder_append(&text, STR_LIT(SYSV_DEFINE));
        str_builder_append(&text, STR_LIT("\nextern SYSV int asm_main(void);\n"));
    } else {
        str_builder_append(&text, STR_LIT("extern int asm_main(void);\n"));
    }
    str_builder_append(&text, STR_LIT("\nint main(void)\n{\n    return asm_main();\n}\n"));
    return str_builder_result(&text);
}

Str project_sample_wrapper(Arena *arena, const NewProjectOptions *options) {
    StrBuilder text;
    str_builder_init(&text, arena);
    if (options->kind != NEW_PROJECT_GUI) {
        str_builder_append(&text, STR_LIT(
            "/* Wrappers SysV (so compilado no Windows): o asm, escrito em SysV, chama estas"
            " funcoes, que\n"
            " * chamam as de verdade na ABI Win64. Uma por funcao de C usada no asm; declare o"
            " extern e o\n"
            " * %define correspondentes em includes/platform.inc. */\n\n"
            "#include <stdio.h>\n\n"));
        str_builder_append(&text, STR_LIT(SYSV_DEFINE));
        str_builder_append(&text, STR_LIT("\nSYSV int puts_sysv(const char *s)\n"
                                          "{\n"
                                          "    return puts(s);\n"
                                          "}\n"));
        return str_builder_result(&text);
    }
    str_builder_append(&text, STR_LIT(
        "/* Wrappers SysV do SDL3 (so compilados no Windows): o asm, escrito em SysV, chama estas"
        " funcoes,\n"
        " * que chamam o SDL na ABI Win64. Uma por funcao do SDL usada no asm; declare o extern e"
        " o %define\n"
        " * correspondentes em includes/sdl.inc. */\n\n"
        "#include <SDL3/SDL.h>\n\n"));
    str_builder_append(&text, STR_LIT(SYSV_DEFINE));
    for (size_t i = 0; i < PROJECT_SDL_FUNCTION_COUNT; i++) {
        const ProjectSdlFunction *function = &PROJECT_SDL_FUNCTIONS[i];
        bool returns = function->result[0] != 'v';
        str_builder_append_format(&text, "\nSYSV %s %s_sysv(%s)\n{\n    %s%s(%s);\n}\n",
                                  function->result, function->name, function->parameters,
                                  returns ? "return " : "", function->name, function->arguments);
    }
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ sdl.inc */

Str project_sdl_inc(Arena *arena, const NewProjectOptions *options) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, STR_LIT(
        "; sdl.inc - gerado pelo asmdbg (projeto GUI). Constantes e funcoes do SDL3 usadas no"
        " projeto;\n"
        "; para usar outra funcao, declare aqui (e no wrapper, se o projeto usa wrapper).\n"
        "%ifndef SDL_INC\n"
        "%define SDL_INC\n"
        "\n"
        "SDL_INIT_VIDEO      equ 0x00000020\n"
        "SDL_EVENT_QUIT      equ 0x100\n"
        "SDL_EVENT_SIZE      equ 128             ; sizeof(SDL_Event)\n"
        "\n"));
    bool is_sysv = new_project_uses_wrapper(options);
    if (is_sysv) {
        str_builder_append(&text, STR_LIT("%ifdef WIN32\n"));
        for (size_t i = 0; i < PROJECT_SDL_FUNCTION_COUNT; i++) {
            str_builder_append_format(&text, "    extern %s_sysv\n", PROJECT_SDL_FUNCTIONS[i].name);
        }
        for (size_t i = 0; i < PROJECT_SDL_FUNCTION_COUNT; i++) {
            const char *name = PROJECT_SDL_FUNCTIONS[i].name;
            str_builder_append_format(&text, "    %%define %-28s %s_sysv\n", name, name);
        }
        str_builder_append(&text, STR_LIT("%else\n"));
    }
    for (size_t i = 0; i < PROJECT_SDL_FUNCTION_COUNT; i++) {
        str_builder_append_format(&text, "%sextern %s\n", is_sysv ? "    " : "",
                                  PROJECT_SDL_FUNCTIONS[i].name);
    }
    if (is_sysv) {
        str_builder_append(&text, STR_LIT("%endif\n"));
    }
    str_builder_append(&text, STR_LIT("\n%endif\n"));
    return str_builder_result(&text);
}
