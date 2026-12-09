"""P2: novo projeto (CLI) NASM + C com CMake pronto para Windows (win64) e/ou Linux (elf64).

Opcoes (decisao do usuario: caixas de selecao, a implementacao e do dev):
- plataformas: windows, linux ou as duas;
- main em C ou em asm;
- wrapper SysV (padrao do Brick Smash): o asm usa SysV nos dois sistemas e, no Windows, chama C
  por funcoes ``*_sysv`` de wrapper/wrapper_sysv.c (so compilado no Windows). Sem wrapper o asm
  usa a ABI da plataforma (Win64 no Windows, SysV no Linux), com os registradores em macros;
- sample: imprime uma linha com ``puts``; sem sample so o esqueleto (main que devolve 0) ja ligado
  no CMake;
- git init e asmdbg.toml.

O CMakeLists usa ``file(GLOB_RECURSE ... CONFIGURE_DEPENDS)``: arquivo novo em src/ entra no
build sem editar o CMake. No Linux: elf64, DWARF, chamadas externas pela PLT (PIE, padrao do gcc),
``.note.GNU-stack`` em includes/platform.inc e ``-z noexecstack`` no link.
"""

from __future__ import annotations

import re
import shutil
import subprocess
from dataclasses import dataclass, field
from pathlib import Path

PLATFORMS = ("windows", "linux")
NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_-]{0,63}$")


@dataclass
class NewProjectOptions:
    name: str
    location: Path                       # pasta mae; o projeto fica em location/name
    platforms: tuple[str, ...] = ("windows", "linux")
    main_lang: str = "asm"               # "asm" | "c"
    wrapper: bool = False                # wrapper SysV (so muda algo quando windows esta nas plataformas)
    sample: bool = True
    git: bool = False
    toml: bool = True
    kind: str = "cli"                    # "gui" (SDL3) entra na P3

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
    def use_wrapper(self) -> bool:
        return self.wrapper and self.windows

    def validate(self) -> list[str]:
        errs = []
        if not NAME_RE.match(self.name or ""):
            errs.append("nome invalido: use letras, numeros, _ ou - (comecando por letra ou _)")
        if not self.platforms or any(p not in PLATFORMS for p in self.platforms):
            errs.append("escolha Windows, Linux ou os dois")
        if self.main_lang not in ("asm", "c"):
            errs.append("main deve ser em asm ou em C")
        if self.kind != "cli":
            errs.append("projeto GUI (SDL3) ainda nao disponivel")
        if not str(self.location):
            errs.append("escolha a pasta")
        elif self.root.exists() and any(self.root.iterdir()):
            errs.append(f"a pasta {self.root} ja existe e nao esta vazia")
        return errs


# ------------------------------------------------------------------ arquivos

def _cmake(o: NewProjectOptions) -> str:
    n = o.name
    lines = [
        "cmake_minimum_required(VERSION 3.20)",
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
        if o.sample:
            out += ["    extern puts_sysv", "    %define puts puts_sysv"]
        else:
            out += ["    ; extern puts_sysv", "    ; %define puts puts_sysv"]
        out += ["%else"]
        out += ["    extern puts"] if o.sample else ["    ; extern puts"]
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
        if o.sample:
            out += ["extern puts", ""]
    out.append("%endif")
    return "\n".join(out) + "\n"


def _asm_file(o: NewProjectOptions) -> str:
    head = ['%include "platform.inc"', ""]
    fn = "main" if o.main_lang == "asm" else "asm_main"
    sysv = o.use_wrapper
    body: list[str] = [f"global {fn}", ""]
    if o.sample:
        body += ["section .data", 'msg: db "Ola do asm!", 0', ""]
    body += ["section .text", ""]
    if o.main_lang == "asm":
        body.append("; main: chamada pela CRT na ABI da plataforma")
    else:
        body.append("; asm_main: chamada pelo main.c (ABI " + ("SysV" if sysv else "da plataforma") + ")")
    body.append(f"{fn}:")
    if not o.sample:
        body += ["    xor eax, eax", "    ret"]
    elif sysv and o.main_lang == "asm":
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
    if o.sample:
        lines += ["SYSV int puts_sysv(const char *s)", "{", "    return puts(s);", "}"]
    else:
        lines += ["/* exemplo:", "SYSV int puts_sysv(const char *s)", "{", "    return puts(s);", "}", "*/"]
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
    lines.append('known_externs = ["puts"]')
    if o.use_wrapper:
        lines += ["", "[[abi_rule]]                         # main e chamada pela CRT na ABI da plataforma",
                  'match = "main"', f'abi = "{plat}"', "", "[[abi_rule]]                         # wrappers SysV",
                  'match = "*_sysv"', 'abi = "sysv"']
    return "\n".join(lines) + "\n"


def files_for(o: NewProjectOptions) -> dict[str, str]:
    out = {
        "CMakeLists.txt": _cmake(o),
        "includes/platform.inc": _platform_inc(o),
        f"src/{o.name if o.main_lang == 'c' else 'main'}.asm": _asm_file(o),
        ".gitignore": "cmake-build-*/\nbuild-*/\n",
    }
    if o.main_lang == "c":
        out["src/main.c"] = _main_c(o)
    if o.use_wrapper:
        out["wrapper/wrapper_sysv.c"] = _wrapper_c(o)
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
    main = root / ("src/main.c" if o.main_lang == "c" else "src/main.asm")
    return {"root": str(root), "files": sorted(files), "main": str(main), "notes": notes}
