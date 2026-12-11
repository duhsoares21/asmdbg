"""P2: novo projeto (CLI) NASM + C com CMake pronto para Windows (win64) e/ou Linux (elf64).

Opcoes (decisao do usuario: caixas de selecao, a implementacao e do dev):
- plataformas: windows, linux ou as duas;
- main em C ou em asm;
- wrapper C SysV: o asm usa SysV nos dois sistemas e, no Windows, chama C por funcoes ``*_sysv``
  de wrapper/wrapper_sysv.c (so compilado no Windows). Sem wrapper o asm usa a ABI da plataforma
  (Win64 no Windows, SysV no Linux);
- platform.inc (opcional): includes/platform.inc com o que muda entre os sistemas (bits 64,
  default rel, EXTCALL, .note.GNU-stack, registradores dos argumentos ou a ponte do wrapper). O
  sample usa, entao vem junto com ele;
- sample: imprime uma linha com ``puts``. Sem sample o projeto e em branco: so a configuracao de
  build (CMake, .gitignore, asmdbg.toml) e os fontes vazios ja ligados no CMake (main.asm, ou
  main.c + <nome>.asm, e wrapper/wrapper_sysv.c se marcado); nenhum codigo;
- git init e asmdbg.toml;
- tipo CLI ou GUI (P3): GUI liga o SDL3 - no Windows o pacote oficial de desenvolvimento para MinGW
  (FetchContent com URL e SHA256 fixos, DLL copiada ao lado do exe), no Linux o SDL3 do sistema e,
  se nao houver, o fonte oficial (FetchContent, tambem com SHA256). O sample abre uma janela em
  branco com o laco de eventos (SDL_Init, SDL_CreateWindowAndRenderer, SDL_PollEvent, desenho,
  SDL_Delay, destruir e SDL_Quit); sem sample so o CMake ja ligado ao SDL e os fontes vazios.
- tipo DOS .COM (16 bits): sem CMake e sem C; o asmdbg so monta (``nasm -f bin``) src/main.asm em
  build/<nome>.com, que roda e depura no emulador 8086 do asmdbg; a analise roda as regras de DOS
  (DOS001-DOS006) e as que nao dependem de arquitetura. O asmdbg.toml (``target = "com"``) vem sempre:
  e ele que marca o projeto. O sample imprime uma linha pelo INT 21h; sem sample, main.asm vazio.
- tipo DOS .EXE (X7, 16 bits): como o .COM, mas com segmentos (codigo, dados e pilha): cada fonte vira
  um objeto OMF (``nasm -f obj``) e o linker do asmdbg gera build/<nome>.exe (MZ). ``target = "exe"``.

O CMakeLists usa ``file(GLOB_RECURSE ... CONFIGURE_DEPENDS)``: arquivo novo em src/ entra no
build sem editar o CMake. No Linux: elf64, DWARF e ``-z noexecstack`` no link (pilha nao executavel
mesmo sem a secao ``.note.GNU-stack``); chamadas externas pela PLT ficam no EXTCALL do platform.inc.
"""

from __future__ import annotations

import re
import shutil
import subprocess
from dataclasses import dataclass, field
from pathlib import Path

PLATFORMS = ("windows", "linux")
KINDS = ("cli", "gui", "com", "exe")

SDL_VERSION = "3.4.22"
SDL_MINGW_URL = f"https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/SDL3-devel-{SDL_VERSION}-mingw.zip"
SDL_MINGW_SHA256 = "18ae5d4d6fd5ee3d2f1b1333d317f849a3e0ac4dc1c607e2d8adc20a652ad24f"
SDL_SOURCE_URL = f"https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/SDL3-{SDL_VERSION}.tar.gz"
SDL_SOURCE_SHA256 = "60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427"

# funcoes do SDL usadas pelo sample (ordem do laco); assinatura C para o wrapper
SDL_FUNCS = [
    ("bool", "SDL_Init", "SDL_InitFlags flags", "flags"),
    ("bool", "SDL_CreateWindowAndRenderer",
     "const char *title, int width, int height, SDL_WindowFlags window_flags, SDL_Window **window, SDL_Renderer **renderer",
     "title, width, height, window_flags, window, renderer"),
    ("bool", "SDL_PollEvent", "SDL_Event *event", "event"),
    ("bool", "SDL_SetRenderDrawColor", "SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a", "renderer, r, g, b, a"),
    ("bool", "SDL_RenderClear", "SDL_Renderer *renderer", "renderer"),
    ("bool", "SDL_RenderPresent", "SDL_Renderer *renderer", "renderer"),
    ("void", "SDL_Delay", "Uint32 ms", "ms"),
    ("void", "SDL_DestroyRenderer", "SDL_Renderer *renderer", "renderer"),
    ("void", "SDL_DestroyWindow", "SDL_Window *window", "window"),
    ("void", "SDL_Quit", "void", ""),
]
NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_-]{0,63}$")


@dataclass
class NewProjectOptions:
    name: str
    location: Path                       # pasta mae; o projeto fica em location/name
    platforms: tuple[str, ...] = ("windows", "linux")
    main_lang: str = "asm"               # "asm" | "c"
    wrapper: bool = False                # wrapper SysV (so muda algo quando windows esta nas plataformas)
    sample: bool = True
    platform_inc: bool = False           # includes/platform.inc (o sample sempre traz)
    git: bool = False
    toml: bool = True
    kind: str = "cli"                    # "cli" | "gui" (SDL3) | "com" (DOS .COM) | "exe" (DOS .EXE), 16 bits

    @property
    def root(self) -> Path:
        return Path(self.location) / self.name

    @property
    def windows(self) -> bool:
        return "windows" in self.platforms

    @property
    def linux(self) -> bool:
        return "linux" in self.platforms

    @property
    def use_platform_inc(self) -> bool:
        return self.platform_inc or self.sample

    @property
    def use_wrapper(self) -> bool:
        return self.wrapper and self.windows

    @property
    def com(self) -> bool:
        """Projeto DOS de 16 bits (.COM ou .EXE): sem CMake, sem C, sem plataforma."""
        return self.kind in ("com", "exe")

    def validate(self) -> list[str]:
        errs = []
        if not NAME_RE.match(self.name or ""):
            errs.append("nome invalido: use letras, numeros, _ ou - (comecando por letra ou _)")
        # DOS .COM nao tem plataforma, main em C, wrapper nem CMake: essas opcoes sao ignoradas
        if not self.com and (not self.platforms or any(p not in PLATFORMS for p in self.platforms)):
            errs.append("escolha Windows, Linux ou os dois")
        if self.main_lang not in ("asm", "c"):
            errs.append("main deve ser em asm ou em C")
        if self.kind not in KINDS:
            errs.append("tipo deve ser cli, gui, com ou exe")
        if not str(self.location):
            errs.append("escolha a pasta")
        elif self.root.exists() and any(self.root.iterdir()):
            errs.append(f"a pasta {self.root} ja existe e nao esta vazia")
        return errs


# ------------------------------------------------------------------ arquivos

def _cmake(o: NewProjectOptions) -> str:
    n = o.name
    lines = [
        f"cmake_minimum_required(VERSION {'3.24' if o.kind == 'gui' else '3.20'})",
        "",
        "# Formato dos objetos do NASM (antes do project(), que habilita a linguagem ASM_NASM)",
        "if(CMAKE_HOST_WIN32)",
        "    set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)",
        "else()",
        "    set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)",
        "endif()",
        "",
        f"project({n} LANGUAGES C ASM_NASM)",
        "",
        "# Fontes: todo .asm e .c de src/ (arquivo novo entra no build sem editar este arquivo;",
        "# CONFIGURE_DEPENDS refaz a lista a cada build)",
        "file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS",
        '    "${CMAKE_SOURCE_DIR}/src/*.asm"',
        '    "${CMAKE_SOURCE_DIR}/src/*.c")',
        f"add_executable({n} ${{PROJECT_SOURCES}})",
        "# linka pelo gcc mesmo so com .asm: entram a CRT e a libc (main e chamada pela CRT)",
        f"set_target_properties({n} PROPERTIES LINKER_LANGUAGE C)",
        "",
        "# NASM: includes/ no caminho do %include",
        f"target_compile_options({n} PRIVATE",
        "    $<$<COMPILE_LANGUAGE:ASM_NASM>:-I${CMAKE_SOURCE_DIR}/includes/>)",
        "",
    ]
    if o.kind == "gui":
        lines += _cmake_sdl(o)
    win = [
        "    # Windows (MinGW-w64): -DWIN32 para os %ifdef dos .asm",
        f"    target_compile_options({n} PRIVATE $<$<COMPILE_LANGUAGE:ASM_NASM>:-DWIN32>)",
    ]
    if o.use_wrapper:
        win += [
            "    # wrappers SysV: o asm (SysV) chama as funcoes de C pelo sufixo _sysv; so no Windows",
            f'    target_sources({n} PRIVATE "${{CMAKE_SOURCE_DIR}}/wrapper/wrapper_sysv.c")',
        ]
    lin = [
        "    # Linux: DWARF para o gdb; pilha nao executavel tambem para .asm sem a secao .note.GNU-stack",
        f"    target_compile_options({n} PRIVATE $<$<COMPILE_LANGUAGE:ASM_NASM>:-g> $<$<COMPILE_LANGUAGE:ASM_NASM>:-Fdwarf>)",
        f"    target_link_options({n} PRIVATE -Wl,-z,noexecstack)",
    ]
    only = "Windows" if not o.linux else "Linux"
    if o.windows and o.linux:
        lines += ["if(WIN32)", *win, "elseif(UNIX AND NOT APPLE)", *lin, "else()",
                  '    message(FATAL_ERROR "plataforma nao suportada por este projeto (Windows ou Linux)")', "endif()"]
    elif o.windows:
        lines += ["if(NOT WIN32)", f'    message(FATAL_ERROR "este projeto foi criado so para {only}")', "endif()", *[l[4:] for l in win]]
    else:
        lines += ["if(NOT (UNIX AND NOT APPLE))", f'    message(FATAL_ERROR "este projeto foi criado so para {only}")', "endif()",
                  *[l[4:] for l in lin]]
    return "\n".join(lines) + "\n"


def _cmake_sdl(o: NewProjectOptions) -> list[str]:
    n = o.name
    win = [
        f"    # SDL3 oficial para MinGW (versao e SHA256 fixos); baixado uma vez por pasta de build",
        "    FetchContent_Declare(sdl3_mingw",
        f"        URL {SDL_MINGW_URL}",
        f"        URL_HASH SHA256={SDL_MINGW_SHA256}",
        "        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)",
        "    FetchContent_MakeAvailable(sdl3_mingw)",
        '    find_package(SDL3 REQUIRED CONFIG PATHS "${sdl3_mingw_SOURCE_DIR}/cmake" NO_DEFAULT_PATH)',
        "    # a DLL vai para a pasta do exe (o programa roda e depura sem mexer no PATH)",
        f"    add_custom_command(TARGET {n} POST_BUILD",
        f"        COMMAND ${{CMAKE_COMMAND}} -E copy_if_different $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:{n}>",
        "        VERBATIM)",
    ]
    lin = [
        "    # SDL3 do sistema; se nao houver, o fonte oficial (versao e SHA256 fixos)",
        "    find_package(SDL3 CONFIG QUIET)",
        "    if(NOT SDL3_FOUND)",
        '        message(STATUS "SDL3 nao encontrado no sistema: compilando o fonte oficial")',
        "        FetchContent_Declare(sdl3_src",
        f"            URL {SDL_SOURCE_URL}",
        f"            URL_HASH SHA256={SDL_SOURCE_SHA256}",
        "            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)",
        "        set(SDL_SHARED ON CACHE BOOL \"\" FORCE)",
        "        set(SDL_TEST_LIBRARY OFF CACHE BOOL \"\" FORCE)",
        "        FetchContent_MakeAvailable(sdl3_src)",
        "        if(NOT SDL_X11 AND NOT SDL_WAYLAND)",
        '            message(WARNING "SDL3 compilado sem X11 nem Wayland: a janela nao abre. Instale os headers de '
        'desenvolvimento (Debian/Ubuntu: libx11-dev libxext-dev libwayland-dev libxkbcommon-dev; Arch: libx11 wayland '
        'libxkbcommon) e apague a pasta de build.")',
        "        endif()",
        "    endif()",
    ]
    out = ["# SDL3 (projeto GUI)", "include(FetchContent)"]
    if o.windows and o.linux:
        out += ["if(WIN32)", *win, "else()", *lin, "endif()"]
    elif o.windows:
        out += [l[4:] for l in win]
    else:
        out += [l[4:] for l in lin]
    out += [f"target_link_libraries({n} PRIVATE SDL3::SDL3)"]
    out.append("")
    return out


def _sdl_inc(o: NewProjectOptions) -> str:
    out = ["; sdl.inc - gerado pelo asmdbg (projeto GUI). Constantes e funcoes do SDL3 usadas no projeto;",
           "; para usar outra funcao, declare aqui (e no wrapper, se o projeto usa wrapper).",
           "%ifndef SDL_INC", "%define SDL_INC", "",
           "SDL_INIT_VIDEO      equ 0x00000020", "SDL_EVENT_QUIT      equ 0x100",
           "SDL_EVENT_SIZE      equ 128             ; sizeof(SDL_Event)", ""]
    names = [f[1] for f in SDL_FUNCS]
    if o.use_wrapper:
        out.append("%ifdef WIN32")
        out += [f"    extern {n}_sysv" for n in names]
        out += [f"    %define {n.ljust(28)} {n}_sysv" for n in names]
        out.append("%else")
        out += [f"    extern {n}" for n in names]
        out.append("%endif")
    else:
        out += [f"extern {n}" for n in names]
    out += ["", "%endif"]
    return "\n".join(out) + "\n"


def _gui_asm(o: NewProjectOptions) -> str:
    fn = "main" if o.main_lang == "asm" else "asm_main"
    head = ['%include "platform.inc"', '%include "sdl.inc"', "", f"global {fn}", ""]
    body = ["section .data", 'title: db "asmdbg + SDL3", 0', "", "section .bss", "window:   resq 1", "renderer: resq 1",
            "event:    resb SDL_EVENT_SIZE", "", "section .text", ""]
    if o.use_wrapper:
        # asm em SysV nos dois sistemas (rdi, rsi, rdx, rcx, r8, r9)
        a1, a2, a3, a4 = "rdi", "rsi", "rdx", "rcx"
        a5 = lambda v: [f"    mov r8, {v}"]            # noqa: E731
        a6 = lambda v: [f"    mov r9, {v}"]            # noqa: E731
        if o.main_lang == "asm":
            enter, leave = ["    SYSV_BRIDGE_ENTER"], ["    SYSV_BRIDGE_LEAVE"]
            body.append("; main: chamada pela CRT na ABI da plataforma (a ponte guarda o que a Win64 manda preservar)")
        else:
            enter, leave = ["    sub rsp, 8                      ; entra com rsp = 8 mod 16: alinha para os calls"], ["    add rsp, 8"]
            body.append("; asm_main: chamada pelo main.c em SysV")
    else:
        a1, a2, a3, a4 = "ARG1", "ARG2", "ARG3", "ARG4"
        a5 = lambda v: [f"    SET_ARG5 {v}"]         # noqa: E731
        a6 = lambda v: [f"    SET_ARG6 {v}"]         # noqa: E731
        enter = ["    sub rsp, SHADOW + 24            ; shadow space (Win64) + argumentos 5 e 6 + alinhamento de 16"]
        leave = ["    add rsp, SHADOW + 24"]
        body.append(f"; {fn}: ABI da plataforma (Win64 no Windows, SysV no Linux)")
    body += [f"{fn}:", *enter,
             f"    mov {a1}, SDL_INIT_VIDEO", "    call EXTCALL(SDL_Init)", "    test al, al", "    jz .fail", "",
             f"    lea {a1}, [rel title]", f"    mov {a2}, 800", f"    mov {a3}, 600", f"    xor {a4}, {a4}                    ; SDL_WindowFlags",
             "    lea rax, [rel window]", *a5("rax"), "    lea rax, [rel renderer]", *a6("rax"),
             "    call EXTCALL(SDL_CreateWindowAndRenderer)", "    test al, al", "    jz .quit", "",
             ".loop:", f"    lea {a1}, [rel event]", "    call EXTCALL(SDL_PollEvent)", "    test al, al", "    jz .draw",
             "    cmp dword [rel event], SDL_EVENT_QUIT  ; SDL_Event.type", "    je .done", "    jmp .loop", "",
             ".draw:", f"    mov {a1}, [rel renderer]", f"    mov {a2}, 20", f"    mov {a3}, 12", f"    mov {a4}, 40", *a5("255"),
             "    call EXTCALL(SDL_SetRenderDrawColor)", f"    mov {a1}, [rel renderer]", "    call EXTCALL(SDL_RenderClear)",
             f"    mov {a1}, [rel renderer]", "    call EXTCALL(SDL_RenderPresent)", f"    mov {a1}, 16",
             "    call EXTCALL(SDL_Delay)", "    jmp .loop", "",
             ".done:", f"    mov {a1}, [rel renderer]", "    call EXTCALL(SDL_DestroyRenderer)", f"    mov {a1}, [rel window]",
             "    call EXTCALL(SDL_DestroyWindow)", ".quit:", "    call EXTCALL(SDL_Quit)", "    xor eax, eax", *leave, "    ret", "",
             ".fail:", "    mov eax, 1", *leave, "    ret"]
    return "\n".join(head + body) + "\n"


def _gui_wrapper_c(o: NewProjectOptions) -> str:
    lines = ["/* Wrappers SysV do SDL3 (so compilados no Windows): o asm, escrito em SysV, chama estas funcoes,",
             " * que chamam o SDL na ABI Win64. Uma por funcao do SDL usada no asm; declare o extern e o %define",
             " * correspondentes em includes/sdl.inc. */", "", "#include <SDL3/SDL.h>", "",
             "#ifdef _WIN32", "#define SYSV __attribute__((sysv_abi))", "#else", "#define SYSV", "#endif", ""]
    for ret, name, params, args in SDL_FUNCS:
        call = f"{name}({args})"
        lines += [f"SYSV {ret} {name}_sysv({params})", "{", f"    {'return ' if ret != 'void' else ''}{call};", "}", ""]
    return "\n".join(lines).rstrip("\n") + "\n"


_XMM_SAVE = "\n".join(f"    movdqa [rsp+{16 * i}], xmm{6 + i}" for i in range(10))
_XMM_LOAD = "\n".join(f"    movdqa xmm{6 + i}, [rsp+{16 * i}]" for i in range(10))


def _platform_inc(o: NewProjectOptions) -> str:
    out = [
        "; platform.inc - gerado pelo asmdbg (novo projeto). O que muda entre os sistemas fica aqui;",
        "; todo .asm do projeto inclui este arquivo antes de qualquer secao.",
        "%ifndef PLATFORM_INC",
        "%define PLATFORM_INC",
        "",
        "bits 64",
        "default rel                         ; [label] relativo ao RIP (obrigatorio em PIE e no Windows x64)",
        "",
    ]
    if o.linux:
        out += [
            "%ifndef WIN32",
            "    ; Linux: pilha nao executavel (sem esta secao o ld avisa \"missing .note.GNU-stack\")",
            "    section .note.GNU-stack noalloc noexec nowrite progbits",
            "    ; PIE (padrao do gcc): funcao de biblioteca compartilhada e chamada pela PLT",
            "    %define EXTCALL(f) f wrt ..plt",
            "%else",
            "    %define EXTCALL(f) f",
            "%endif",
        ]
    else:
        out += ["%define EXTCALL(f) f                 ; Windows: o linker resolve pela biblioteca de importacao"]
    out.append("")
    if o.use_wrapper:
        out += [
            "; ABI do codigo asm: SysV nos dois sistemas (rdi, rsi, rdx, rcx, r8, r9; sem shadow space).",
            "; No Windows as funcoes de C sao chamadas pelos wrappers de wrapper/wrapper_sysv.c (sufixo",
            "; _sysv): declare aqui o extern e o %define de cada funcao nova, nos dois ramos.",
            "%ifdef WIN32",
        ]
        if not o.sample:
            out += ["    ; exemplo: extern puts_sysv", "    ;          %define puts puts_sysv"]
        elif o.kind == "gui":
            out += ["    ; funcoes do SDL: includes/sdl.inc"]
        else:
            out += ["    extern puts_sysv", "    %define puts puts_sysv"]
        out += ["%else"]
        if not o.sample:
            out += ["    ; exemplo: extern puts"]
        elif o.kind == "gui":
            out += ["    ; funcoes do SDL: includes/sdl.inc"]
        else:
            out += ["    extern puts"]
        out += ["%endif", ""]
        if o.main_lang == "asm":
            out += [
                "; main e chamada pela CRT na ABI da plataforma. No Windows (Win64) o chamado preserva rdi, rsi",
                "; e xmm6-xmm15, que no SysV sao livres: a ponte guarda esses registradores e deixa rsp",
                "; alinhado em 16 para os calls SysV. No Linux so alinha.",
                "%ifdef WIN32",
                "%macro SYSV_BRIDGE_ENTER 0",
                "    push rdi",
                "    push rsi",
                "    sub rsp, 168                    ; 160 para xmm6-xmm15 + 8 de alinhamento",
                _XMM_SAVE,
                "%endmacro",
                "%macro SYSV_BRIDGE_LEAVE 0",
                _XMM_LOAD,
                "    add rsp, 168",
                "    pop rsi",
                "    pop rdi",
                "%endmacro",
                "%else",
                "%macro SYSV_BRIDGE_ENTER 0",
                "    sub rsp, 8                      ; alinha rsp em 16 para os calls",
                "%endmacro",
                "%macro SYSV_BRIDGE_LEAVE 0",
                "    add rsp, 8",
                "%endmacro",
                "%endif",
                "",
            ]
    else:
        regs = []
        if o.windows:
            regs += ["%ifdef WIN32",
                     "    ; Win64: argumentos em rcx, rdx, r8, r9; 32 bytes de shadow space antes de cada call",
                     "    %define ARG1 rcx", "    %define ARG2 rdx", "    %define ARG3 r8", "    %define ARG4 r9",
                     "    %define SHADOW 32"]
        if o.linux:
            regs += ["%else" if o.windows else "%ifndef WIN32",
                     "    ; SysV: argumentos em rdi, rsi, rdx, rcx (r8, r9); sem shadow space",
                     "    %define ARG1 rdi", "    %define ARG2 rsi", "    %define ARG3 rdx", "    %define ARG4 rcx",
                     "    %define SHADOW 0"]
        regs.append("%endif")
        out += ["; ABI do codigo asm: a da plataforma. Os registradores dos 4 primeiros argumentos e o",
                "; shadow space ficam nestas macros, para o mesmo codigo servir nos dois sistemas.", *regs, ""]
        if o.kind == "gui":
            out += ["; argumentos 5 e 6: na pilha acima do shadow space (Win64) ou em r8/r9 (SysV)"]
            if o.windows:
                out += ["%ifdef WIN32", "%macro SET_ARG5 1", "    mov qword [rsp+32], %1", "%endmacro",
                        "%macro SET_ARG6 1", "    mov qword [rsp+40], %1", "%endmacro"]
            if o.linux:
                out += ["%else" if o.windows else "%ifndef WIN32", "%macro SET_ARG5 1", "    mov r8, %1", "%endmacro",
                        "%macro SET_ARG6 1", "    mov r9, %1", "%endmacro"]
            out += ["%endif", ""]
        if o.sample and o.kind == "cli":
            out += ["extern puts", ""]
    out.append("%endif")
    return "\n".join(out) + "\n"


def _asm_file(o: NewProjectOptions) -> str:
    head = ['%include "platform.inc"', ""]
    fn = "main" if o.main_lang == "asm" else "asm_main"
    sysv = o.use_wrapper
    body: list[str] = [f"global {fn}", "", "section .data", 'msg: db "Ola do asm!", 0', "", "section .text", ""]
    if o.main_lang == "asm":
        body.append("; main: chamada pela CRT na ABI da plataforma")
    else:
        body.append("; asm_main: chamada pelo main.c (ABI " + ("SysV" if sysv else "da plataforma") + ")")
    body.append(f"{fn}:")
    if sysv and o.main_lang == "asm":
        body += ["    SYSV_BRIDGE_ENTER", "    lea rdi, [rel msg]", "    call EXTCALL(puts)", "    xor eax, eax",
                 "    SYSV_BRIDGE_LEAVE", "    ret"]
    elif sysv:
        body += ["    sub rsp, 8                      ; entra com rsp = 8 mod 16: alinha para o call",
                 "    lea rdi, [rel msg]", "    call EXTCALL(puts)", "    xor eax, eax", "    add rsp, 8", "    ret"]
    else:
        body += ["    sub rsp, SHADOW + 8             ; shadow space (Win64) + alinhamento de 16 no call",
                 "    lea ARG1, [rel msg]", "    call EXTCALL(puts)", "    xor eax, eax", "    add rsp, SHADOW + 8", "    ret"]
    return "\n".join(head + body) + "\n"


def _main_c(o: NewProjectOptions) -> str:
    lines = ["/* main em C: chama a parte em asm (src/" + o.name + ".asm). */", ""]
    if o.use_wrapper:
        lines += ["/* o asm usa SysV nos dois sistemas: no Windows a chamada precisa do atributo */",
                  "#ifdef _WIN32", "#define SYSV __attribute__((sysv_abi))", "#else", "#define SYSV", "#endif", "",
                  "extern SYSV int asm_main(void);"]
    else:
        lines += ["extern int asm_main(void);"]
    lines += ["", "int main(void)", "{", "    return asm_main();", "}"]
    return "\n".join(lines) + "\n"


def _wrapper_c(o: NewProjectOptions) -> str:
    lines = ["/* Wrappers SysV (so compilado no Windows): o asm, escrito em SysV, chama estas funcoes, que",
             " * chamam as de verdade na ABI Win64. Uma por funcao de C usada no asm; declare o extern e o",
             " * %define correspondentes em includes/platform.inc. */", "",
             "#include <stdio.h>", "", "#ifdef _WIN32", "#define SYSV __attribute__((sysv_abi))", "#else",
             "#define SYSV", "#endif", ""]
    lines += ["SYSV int puts_sysv(const char *s)", "{", "    return puts(s);", "}"]
    return "\n".join(lines) + "\n"


def _toml(o: NewProjectOptions) -> str:
    win = o.windows
    lines = ["# asmdbg.toml - gerado pelo asmdbg (novo projeto); sem ele a UI tambem detecta o projeto.",
             "# Descreve o build " + ("do Windows (o asmdbg depura no Windows)." if win else "do Linux (so analise)."),
             'sources = ["src/**/*.asm"]', 'include_dirs = ["includes"]']
    if win:
        lines.append('defines = ["WIN32"]')
    else:
        lines.append('format = "elf64"')
    c_src = []
    if o.main_lang == "c":
        c_src.append("src/**/*.c")
    if o.use_wrapper:
        c_src.append("wrapper/*.c")
    lines.append("c_sources = [" + ", ".join(f'"{c}"' for c in c_src) + "]")
    lines.append('entry_points = ["main"]')
    plat = "win64" if win else "sysv"
    lines.append(f'default_abi = "{plat}"                 # externos sem regra')
    lines.append(f'internal_abi = "{"sysv" if o.use_wrapper else plat}"                # funcoes asm do projeto')
    known = [] if not o.sample else ["puts"] if o.kind == "cli" else [f[1] for f in SDL_FUNCS]
    lines.append("known_externs = [" + ", ".join(f'"{n}"' for n in known) + "]")
    if o.use_wrapper:
        lines += ["", "[[abi_rule]]                         # main e chamada pela CRT na ABI da plataforma",
                  'match = "main"', f'abi = "{plat}"', "", "[[abi_rule]]                         # wrappers SysV",
                  'match = "*_sysv"', 'abi = "sysv"']
    return "\n".join(lines) + "\n"


# ------------------------------------------------------------------ DOS .COM (16 bits)

COM_SAMPLE = """bits 16
org 100h

section .text

start:
    mov ah, 09h
    mov dx, msg
    int 21h

    mov ax, 4C00h
    int 21h

section .data

msg: db "Ola do DOS!", 13, 10, "$"
"""


def _com_toml(o: NewProjectOptions) -> str:
    return "\n".join([
        "# asmdbg.toml - gerado pelo asmdbg (novo projeto DOS .COM).",
        "# target = \"com\": o asmdbg so monta (nasm -f bin) o primeiro fonte de 'sources' em 'output';",
        "# Executar roda e depura o .COM no emulador 8086 do asmdbg; a analise roda as regras de DOS (DOS001-DOS006)",
        "# e as que nao dependem de arquitetura.",
        'target = "com"',
        'format = "bin"',
        'sources = ["src/main.asm"]',
        'include_dirs = ["src"]                # %include "x.inc" com o .inc ao lado do main.asm',
        f'output = "build/{o.name}.com"',
        'entry_points = ["start"]',
    ]) + "\n"


EXE_SAMPLE = """bits 16

segment code

..start:                            ; ponto de entrada do .EXE (o DOS entra com DS = ES = PSP)
    mov ax, data
    mov ds, ax                      ; DS = segmento dos dados

    mov ah, 09h
    mov dx, msg
    int 21h

    mov ax, 4C00h
    int 21h

segment data

msg: db "Ola do DOS (.EXE)!", 13, 10, "$"

segment stack stack                 ; pilha: o linker poe SS:SP no fim deste segmento
    resb 256
"""


def _exe_toml(o: NewProjectOptions) -> str:
    return "\n".join([
        "# asmdbg.toml - gerado pelo asmdbg (novo projeto DOS .EXE).",
        "# target = \"exe\": cada fonte de 'sources' e montado com nasm -f obj e o linker do asmdbg gera o .EXE",
        "# (MZ) em 'output', com um .map ao lado. O programa comeca no label ..start. Executar roda e depura o",
        "# .EXE no emulador 8086 do asmdbg; a analise roda as regras de DOS (DOS001-DOS006) e as que nao",
        "# dependem de arquitetura.",
        'target = "exe"',
        'sources = ["src/main.asm"]            # outros .asm entram aqui (global/extern entre eles)',
        'include_dirs = ["src"]',
        f'output = "build/{o.name}.exe"',
        'entry_points = ["..start"]',
    ]) + "\n"


def _com_files(o: NewProjectOptions) -> dict[str, str]:
    if o.kind == "exe":
        return {".gitignore": "build/\n", "src/main.asm": EXE_SAMPLE if o.sample else "", "asmdbg.toml": _exe_toml(o)}
    return {".gitignore": "build/\n", "src/main.asm": COM_SAMPLE if o.sample else "", "asmdbg.toml": _com_toml(o)}


def files_for(o: NewProjectOptions) -> dict[str, str]:
    if o.com:
        return _com_files(o)
    asm = f"src/{o.name if o.main_lang == 'c' else 'main'}.asm"
    out = {"CMakeLists.txt": _cmake(o), ".gitignore": "cmake-build-*/\nbuild-*/\n"}
    if o.use_platform_inc:
        out["includes/platform.inc"] = _platform_inc(o)
    if o.sample:
        out[asm] = _gui_asm(o) if o.kind == "gui" else _asm_file(o)
        if o.main_lang == "c":
            out["src/main.c"] = _main_c(o)
        if o.use_wrapper:
            out["wrapper/wrapper_sysv.c"] = _gui_wrapper_c(o) if o.kind == "gui" else _wrapper_c(o)
        if o.kind == "gui":
            out["includes/sdl.inc"] = _sdl_inc(o)
    else:
        # projeto em branco: fontes vazios ja ligados no CMake; com platform.inc, so o %include
        out[asm] = '%include "platform.inc"\n' if o.use_platform_inc else ""
        if o.main_lang == "c":
            out["src/main.c"] = ""
        if o.use_wrapper:
            out["wrapper/wrapper_sysv.c"] = ""
    if o.toml:
        out["asmdbg.toml"] = _toml(o)
    return out


def create(o: NewProjectOptions) -> dict:
    """Cria o projeto; devolve {root, files, notes}. Erro de validacao vira ValueError."""
    errs = o.validate()
    if errs:
        raise ValueError("; ".join(errs))
    root = o.root
    root.mkdir(parents=True, exist_ok=True)
    files = files_for(o)
    for rel, text in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8", newline="\n")
    notes = []
    if o.git:
        git = shutil.which("git")
        if git is None:
            notes.append("git nao encontrado: o repositorio nao foi criado")
        else:
            r = subprocess.run([git, "init", "-q", str(root)], capture_output=True, text=True)
            notes.append("repositorio git criado" if r.returncode == 0 else "git init falhou: " + (r.stderr or r.stdout).strip())
    main = root / ("src/main.c" if o.main_lang == "c" and not o.com else "src/main.asm")
    return {"root": str(root), "files": sorted(files), "main": str(main), "notes": notes}
