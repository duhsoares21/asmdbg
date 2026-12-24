"""C core, phase C4 (core/analysis): the C static analysis against the Python one (asmdbg/analysis).

core/tests/analysis_tool prints what the C side produced; the same output is built here from the
Python objects, and the two must be identical:
- catalog: every rule with its title, severity, phase and hint;
- project: asmdbg.toml read into the project settings (corpus cases, examples, and settings that
  exercise patterns, the .asmdbg/ files and the errors);
- program: the functions found, and for every code statement its owner, neighbors, call or
  jump target, register effects and memory accesses (corpus, examples);
- rules: the findings of each family of rules, in the order the analysis found them;
- prototypes: the C prototypes read from c_sources and the headers (corpus cases and C written
  to exercise the reader's corners);
- report: the text, JSON and SARIF reports of the corpus findings.

Paths are compared in lower case (Python's resolve() returns the case on disk). Skipped without
the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import json
import os
import re
import subprocess
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.catalog import RULES
from asmdbg.analysis.memory import access_width, check_memory, simd_alignment, writes_memory
from asmdbg.analysis.program import Program
from asmdbg.analysis.regs import effects
from asmdbg.analysis.cfg_rules import check_cfg
from asmdbg.analysis.flow_rules import check_decided_branches, check_direction_flag, check_flags
from asmdbg.analysis.stack import check_stack
from asmdbg.analysis.dos_rules import check_dos
from asmdbg.analysis.hygiene import check_hygiene
from asmdbg.analysis.liveness import check_liveness
from asmdbg.analysis.resources import check_resources
from asmdbg.analysis.sections import check_sections
from asmdbg.analysis.values import check_values, project_protos
from asmdbg.frontend.parser import Instruction, Mem
from asmdbg.toolchain import resolve
from asmdbg.config import ProjectConfig
from asmdbg.cprotos.cparse import load_protos
from asmdbg.report import formats
from corpus_lib import all_variants
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 (fixture)

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")

# Rules only the C version has: gcc on the C sources (CC*) and LOOP001.
C_ONLY_PHASES = ("C10a", "FX5b")
C_ONLY_IDS = ("CC", "LOOP")

ANALYSIS_TOOL = BUILD / "tests" / "analysis_tool.exe"


def run_tool(*args: str) -> str:
    result = subprocess.run([str(ANALYSIS_TOOL), *args], capture_output=True)
    assert result.returncode == 0, result.stdout.decode("utf-8", "replace")
    return result.stdout.decode("utf-8")


def compare(expected: str, actual: str) -> None:
    """Equality, with the first differing line in the message when it fails."""
    want = expected.split("\n")
    got = actual.split("\n")
    for n, (a, b) in enumerate(zip(want, got)):
        assert b == a, f"line {n}:\n  python: {a}\n  c:      {b}"
    assert len(got) == len(want), f"{len(want)} python lines, {len(got)} c lines"


def dumps(value) -> str:
    return json.dumps(value, indent=1, ensure_ascii=False) + "\n"


# ------------------------------------------------------------------ catalog

def test_catalog_matches():
    """The rules of the Python catalog, then the rules only the C version has, which
    tests/test_core_c_compiler.py and tests/test_core_loop_counter.py cover."""
    expected = [[r.id, r.title, r.severity.value, r.phase, r.hint] for r in RULES.values()]
    got = json.loads(run_tool("catalog"))
    c_only = [rule for rule in got if rule[3] in C_ONLY_PHASES]
    assert [rule[0] for rule in c_only] == ["LOOP001", "CC001", "CC002", "CC003"]
    compare(dumps(expected), dumps([rule for rule in got if rule[3] not in C_ONLY_PHASES]))


# ------------------------------------------------------------------ project

def _text(value) -> str:
    return "" if value is None else str(value)


def project_dump(cfg: ProjectConfig) -> dict:
    def paths(items) -> list[str]:
        return [str(p) for p in items]

    return {
        "root": str(cfg.root),
        "build_dir": _text(cfg.build_dir),
        "sources": paths(cfg.sources),
        "defines": list(cfg.defines),
        "include_dirs": paths(cfg.include_dirs),
        "entry_points": list(cfg.entry_points),
        "default_abi": cfg.default_abi,
        "internal_abi": cfg.internal_abi,
        "abi_rules": [[r.match, r.abi] for r in cfg.abi_rules],
        "c_sources": paths(cfg.c_sources),
        "c_include_dirs": paths(cfg.c_include_dirs),
        "known_externs": list(cfg.known_externs),
        "types": dict(cfg.types),
        "suppress": dict(cfg.suppress),
        "suppress_config": dict(cfg.suppress_config),
        "suppress_local": dict(cfg.suppress_local),
        "format": _text(cfg.format),
        "nasm_format": cfg.nasm_format,
        "nasm": _text(cfg.nasm),
        "nasm_flags": list(cfg.nasm_flags),
        "cwd": _text(cfg.cwd),
        "program": _text(cfg.program),
        "args": list(cfg.args),
        "workdir": _text(cfg.workdir),
        "build_type": cfg.build_type,
        "target": cfg.target,
        "output": _text(cfg.output),
    }


def check_project(tmp_path: Path, settings: dict, root: Path) -> None:
    input_file = tmp_path / "project.json"
    input_file.write_text(json.dumps({"settings": settings, "root": str(root)}), encoding="utf-8")
    expected = dumps(project_dump(ProjectConfig.from_dict(settings, root)))
    compare(expected.lower(), run_tool("project", str(input_file)).lower())


def corpus_settings() -> list[tuple[str, dict, Path]]:
    out = []
    for variant in all_variants():
        data = dict(variant.case.data.get("project", {}))
        data["sources"] = variant.files
        if variant.c_sources is not None:
            data["c_sources"] = variant.c_sources
        data["suppress"] = {"../_shared/*:*": "HYG008", **data.get("suppress", {})}
        out.append((str(variant), data, variant.case.dir))
    return out


@pytest.mark.parametrize("name,settings,root", corpus_settings(), ids=lambda v: v if isinstance(v, str) else "")
def test_project_of_corpus_matches(tmp_path, name, settings, root):
    check_project(tmp_path, settings, root)


def toml_files() -> list[tuple[Path, Path]]:
    import tomllib  # noqa: F401 (the loader below)

    return [(p, p.parent) for p in sorted((REPO / "examples").glob("*/asmdbg.toml"))]


@pytest.mark.parametrize("path,root", toml_files(), ids=lambda v: v.name if isinstance(v, Path) else "")
def test_project_of_toml_files_matches(tmp_path, path, root):
    import tomllib

    check_project(tmp_path, tomllib.loads(path.read_text(encoding="utf-8")), root)


def test_project_with_patterns_and_local_files(tmp_path):
    root = tmp_path / "proj"
    for name in ("src/b.asm", "src/A.asm", "src/deep/c.asm", "lib/x.c", "lib/y.c", "notes.txt"):
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text("", encoding="utf-8")
    (root / ".asmdbg").mkdir()
    (root / ".asmdbg" / "suppress.toml").write_text(
        '[suppress]\n"src/b.asm:*" = "HYG003, STK001"\n"src/A.asm:main" = "ABI001"\n', encoding="utf-8")
    (root / ".asmdbg" / "run.toml").write_text(
        'args = ["-v", "x y"]\nworkdir = "bin"\nbuild_type = "Release"\n', encoding="utf-8")
    settings = {
        "sources": ["src/*.asm", "src/**/*.asm", "missing/*.asm", "explicit.asm"],
        "c_sources": ["lib/*.c"],
        "include_dirs": ["inc", "../shared"],
        "defines": ["WIN32", "X=1"],
        "entry_points": ["GameLoop", "main"],
        "default_abi": "win64",
        "abi_rule": [{"match": "*_sysv", "abi": "sysv"}, {"match": "main", "abi": "win64"}],
        "known_externs": ["SDL_*"],
        "types": {"Score": "TTF_Text*"},
        "suppress": {"src/b.asm:*": "HYG003,HYG006", "src/c.asm:12": "MEM004"},
        "nasm_flags": ["-g", "-Fcv8"],
        "cwd": "build",
        "program": "build/game.exe",
        "args": ["ignored"],
        "build_dir": "cmake-build-debug",
    }
    check_project(tmp_path, settings, root)


@pytest.mark.parametrize("target,format_", [("com", None), ("exe", None), ("", "elf32"), ("", None)])
def test_project_targets_match(tmp_path, target, format_):
    settings = {"target": target, "output": "PROG.COM", "sources": ["main.asm"]}
    if format_:
        settings["format"] = format_
    check_project(tmp_path, settings, tmp_path)


@pytest.mark.parametrize("settings,message", [
    ({"default_abi": "ms"}, "ABI desconhecida: 'ms' (use ('sysv', 'win64'))"),
    ({"internal_abi": "x"}, "ABI desconhecida: 'x' (use ('sysv', 'win64'))"),
    ({"abi_rule": [{"match": "a", "abi": "cdecl"}]}, "ABI desconhecida: 'cdecl' (use ('sysv', 'win64'))"),
    ({"target": "elf"}, "target desconhecido: 'elf' (use '' ou 'com' ou 'exe')"),
])
def test_project_errors_match(tmp_path, settings, message):
    with pytest.raises(ValueError, match=r"^" + __import__("re").escape(message) + "$"):
        ProjectConfig.from_dict(settings, tmp_path)
    input_file = tmp_path / "project.json"
    input_file.write_text(json.dumps({"settings": settings, "root": str(tmp_path)}), encoding="utf-8")
    result = subprocess.run([str(ANALYSIS_TOOL), "project", str(input_file)], capture_output=True)
    assert result.returncode == 1
    assert result.stdout.decode("utf-8").strip() == f"error: {message}"


# ------------------------------------------------------------------ program

NASM = resolve().get("nasm")


def program_dump(prog: Program) -> dict:
    functions = [
        {"unit": f.key.unit, "name": f.name, "label": f.label_index, "entry": f.entry,
         "file": prog.location(f.site).file, "line": f.site.line,
         "reasons": [r for r in ("call", "global", "entry", "orphan") if r in f.reasons]}
        for f in prog.functions.values()
    ]
    units = []
    for u in prog.units:
        statements = {}
        for sec, order in u.order.items():
            for i in order:
                owner = prog.owner(u.index, i)
                item = {"owner": owner.name if owner else None, "first": u.first_instr_from(i),
                        "jump_target": i in prog.jump_targets(u.index)}
                op = u.st(i).op
                if isinstance(op, Instruction):
                    t = prog.target(u.index, op)
                    e = effects(op)
                    item["instruction"] = {
                        "next": u.next_instr(i), "previous": u.prev_instr(i),
                        "target": [t.kind, t.name, t.unit, t.index],
                        "reads": sorted(e.reads), "writes": list(e.writes),
                        "partial": sorted(e.partial),
                        "accesses": [[k, access_width(op, o), writes_memory(op, k)]
                                     for k, o in enumerate(op.operands) if isinstance(o, Mem)],
                        "simd": simd_alignment(op),
                    }
                statements[str(i)] = item
        units.append({"sections": [[sec, order] for sec, order in u.order.items()],
                      "statements": statements})
    return {"functions": functions, "units": units}


def check_program(tmp_path: Path, settings: dict, root: Path) -> None:
    input_file = tmp_path / "program.json"
    input_file.write_text(json.dumps({"settings": settings, "root": str(root), "nasm": NASM}),
                          encoding="utf-8")
    expected = dumps(program_dump(Program(ProjectConfig.from_dict(settings, root))))
    compare(expected.lower(), run_tool("program", str(input_file)).lower())


def program_cases() -> list[tuple[str, dict, Path]]:
    import tomllib

    cases = corpus_settings()
    for path, root in toml_files():
        name = f"{path.parent.name}-{root.name}"
        cases.append((name, tomllib.loads(path.read_text(encoding="utf-8")), root))
    return cases


@pytest.mark.skipif(NASM is None, reason="nasm not installed")
@pytest.mark.parametrize("name,settings,root", program_cases(),
                         ids=lambda v: v if isinstance(v, str) else "")
def test_program_matches(tmp_path, name, settings, root):
    check_program(tmp_path, settings, root)


# ------------------------------------------------------------------ rules

FAMILIES = {"stack": check_stack, "flags": check_flags, "decided_branches": check_decided_branches,
            "direction_flag": check_direction_flag, "cfg": check_cfg, "values": check_values,
            "liveness": lambda prog: check_liveness(prog, project_protos(prog)), "memory": check_memory,
            "resources": lambda prog: check_resources(prog, project_protos(prog)),
            "hygiene": lambda prog: check_hygiene(prog, project_protos(prog)),
            "sections": check_sections, "dos": lambda prog: check_dos(prog, exe=prog.cfg.is_exe)}


def check_rules(tmp_path: Path, family: str, settings: dict, root: Path) -> None:
    input_file = tmp_path / "rules.json"
    input_file.write_text(json.dumps({"settings": settings, "root": str(root), "nasm": NASM}),
                          encoding="utf-8")
    findings = FAMILIES[family](Program(ProjectConfig.from_dict(settings, root)))
    expected = dumps([formats.to_dict(f) for f in findings])
    compare(expected, run_tool("rules", family, str(input_file)))


@pytest.mark.skipif(NASM is None, reason="nasm not installed")
@pytest.mark.parametrize("family", sorted(FAMILIES))
@pytest.mark.parametrize("name,settings,root", program_cases(),
                         ids=lambda v: v if isinstance(v, str) else "")
def test_rules_match(tmp_path, family, name, settings, root):
    check_rules(tmp_path, family, settings, root)


# ------------------------------------------------------------------ check


def check_whole(tmp_path: Path, settings: dict, root: Path) -> None:
    input_file = tmp_path / "check.json"
    input_file.write_text(json.dumps({"settings": settings, "root": str(root), "nasm": NASM,
                                      "keep_suppressed": True}), encoding="utf-8")
    try:
        findings = api.check(ProjectConfig.from_dict(settings, root), keep_suppressed=True)
    except ValueError as exc:
        result = subprocess.run([str(ANALYSIS_TOOL), "check", str(input_file)], capture_output=True)
        assert result.returncode == 1 and result.stdout.startswith(b"error: "), str(exc)
        return
    expected = dumps([formats.to_dict(f) | {"suppressed": f.suppressed} for f in findings])
    got = json.loads(run_tool("check", str(input_file)))
    compare(expected, dumps([f for f in got if not f["id"].startswith(C_ONLY_IDS)]))


@pytest.mark.skipif(NASM is None, reason="nasm not installed")
@pytest.mark.parametrize("name,settings,root", program_cases(),
                         ids=lambda v: v if isinstance(v, str) else "")
def test_check_matches(tmp_path, name, settings, root):
    check_whole(tmp_path, settings, root)


def test_check_rejects_bad_suppress(tmp_path):
    root = REPO / "examples" / "crashdemo"
    for suppress in ({"sem-dois-pontos": "STK001"}, {"*.asm:*": "XYZ999"}):
        settings = {"sources": ["game.asm"], "suppress": suppress}
        input_file = tmp_path / "check.json"
        input_file.write_text(json.dumps({"settings": settings, "root": str(root), "nasm": NASM,
                                          "keep_suppressed": False}), encoding="utf-8")
        result = subprocess.run([str(ANALYSIS_TOOL), "check", str(input_file)], capture_output=True)
        assert result.returncode == 1 and b"[suppress]" in result.stdout


CORE = BUILD / "asmdbg.exe"


def without_loop_findings(report: str) -> tuple[str, int]:
    """The text report without LOOP001 (only the C version has it), and how many there were."""
    kept, removed, is_dropping = [], 0, False
    for line in report.split("\n"):
        if not line.startswith("    "):
            is_dropping = " warning LOOP001: " in line
            removed += is_dropping
        if not is_dropping:
            kept.append(line)
    text = "\n".join(kept)
    if removed:
        total, errors, warnings = map(int, re.findall(r"\d+", kept[-2]))
        text = text.replace(kept[-2], f"{total - removed} achado(s): {errors} erro(s), "
                                      f"{warnings - removed} aviso(s)")
    return text, removed


def check_command(tmp_path: Path, path: Path, root: Path) -> None:
    """asmdbg.exe check prints the text report of asmdbg check and exits the same way."""
    config = ProjectConfig.load(path, root=root)
    findings = api.check(config)
    env = dict(os.environ, PATH=str(Path(NASM).parent) + os.pathsep + os.environ["PATH"])
    result = subprocess.run([str(CORE), "check", "--config", str(path), "--root", str(root)],
                            capture_output=True, env=env)
    report = result.stdout.decode("utf-8").replace("\r\n", "\n")
    got, only_c = without_loop_findings(report)
    count = len(findings) + only_c
    assert result.returncode == (1 if count else 0), result.stderr.decode("utf-8", "replace")
    compare(formats.FORMATS["text"](findings), got)
    output = tmp_path / "report.json"
    result = subprocess.run([str(CORE), "check", "--config", str(path), "--root", str(root),
                             "--format", "json", "-o", str(output)], capture_output=True, env=env)
    summary = report.splitlines()[-1]
    assert result.stdout.decode("utf-8").replace("\r\n", "\n") == summary + "\n"
    assert len(json.loads(output.read_text(encoding="utf-8"))["findings"]) == count


@pytest.mark.skipif(NASM is None, reason="nasm not installed")
@pytest.mark.parametrize("path,root", toml_files(), ids=lambda v: v.name if isinstance(v, Path) else "")
def test_core_check_command_matches(tmp_path, path, root):
    check_command(tmp_path, path, root)


# ------------------------------------------------------------------ prototypes


def protos_json(protos) -> str:
    def type_(t):
        return [str(t), t.kind, t.bits]
    functions = {
        name: {"result": type_(f.ret), "parameters": [[p.name, type_(p.type)] for p in f.params],
               "variadic": f.variadic, "defined": f.defined, "file": str(f.file), "line": f.line,
               "sysv": f.sysv_attr}
        for name, f in protos.funcs.items()
    }
    value = {"functions": functions, "typedefs": protos.typedefs, "defines": protos.defines,
             "variables": {n: str(v) for n, v in protos.variables.items()}}
    return json.dumps(value, indent=1, ensure_ascii=False) + "\n"


def compare_protos(tmp_path, sources, include_dirs, wanted, llp64):
    expected = protos_json(load_protos([Path(s) for s in sources], [Path(d) for d in include_dirs],
                                       set(wanted), llp64))
    input_file = tmp_path / "protos.json"
    input_file.write_text(json.dumps({"sources": [str(s) for s in sources],
                                      "include_dirs": [str(d) for d in include_dirs],
                                      "wanted": sorted(wanted), "llp64": llp64}),
                          encoding="utf-8")
    actual = json.dumps(json.loads(run_tool("prototypes", str(input_file))), indent=1,
                        ensure_ascii=False) + "\n"
    compare(expected, actual)


def project_wanted(config):
    return {name for unit in Program(config).units for name in unit.table.externs}


def c_variants():
    return [v for v in all_variants() if v.config().c_sources or v.config().c_include_dirs]


@pytest.mark.parametrize("variant", c_variants(), ids=lambda v: f"{v.case.dir.name}-{v.name}")
def test_prototypes_corpus_match(tmp_path, variant):
    config = variant.config()
    compare_protos(tmp_path, config.c_sources, config.c_include_dirs, project_wanted(config),
                   config.default_abi == "win64")


CORNERS = r"""
#include <stdint.h>
#define API_CALL
#define WIDTH 640
#define COUNT WIDTH
#define SELF SELF
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define LONG_MACRO 1 + \
    2
/* a comment spanning
   two lines: int ignored(void); */
typedef struct Point Point;
typedef struct { int x; } Anonymous;
typedef enum Color Color;
typedef unsigned long ulong_t;
typedef ulong_t size_alias;
typedef const char *text_t;
typedef text_t *text_list;
typedef void (*callback_t)(int, void *);
typedef int vector_t[4];
extern int counter;
static const char *names[3] = { "a", "b", "c" };
int matrix[WIDTH][2];
unsigned u;
API_CALL int add(int a, int b);
static inline long long twice(long long v) { return v * 2; }
double scale(float factor, double, unsigned long int n, long double precise);
void with_callback(void (*fn)(int), int (*)(void), callback_t again);
int printf_like(const char *format, ...);
Point *make_point(int x, int y) { Point *p = 0; { int nested = 1; } return p; }
text_list split(text_t text, size_alias *count);
_Bool is_ok(bool a, signed char c, unsigned short s, short int t, long int l);
void array_param(int values[], char name[COUNT], Color c);
int add(int a, int b) { return a + b; }
int add(int x, int y);
__attribute__((sysv_abi)) void sysv_call(void);
__declspec(dllexport) void exported(uint32_t flags, Uint8 small, SDL_WindowFlags w);
struct Node { int v; struct Node *next; };
struct Node *first(struct Node **list);
enum { A, B };
void after_enum(int signed, int unsigned);
int SELF(int restrict);
const volatile int *const qualifiers(register int r, int *restrict p);
int  spaced   (  int   a ,  int * * b  )  ;
void k_and_r(a) int a; { }
unknown_t mystery(other_t thing);
"""


@pytest.mark.parametrize("llp64", [False, True])
def test_prototypes_corners_match(tmp_path, llp64):
    source = tmp_path / "corners.c"
    source.write_text(CORNERS, encoding="utf-8")
    compare_protos(tmp_path, [source], [], [], llp64)


def test_prototypes_headers_match(tmp_path):
    include = tmp_path / "include"
    (include / "sub").mkdir(parents=True)
    (include / "a.h").write_text("#define DECL extern\ntypedef int handle_t;\n"
                                 "DECL handle_t open_it(const char *path);\nint unrelated(void);\n",
                                 encoding="utf-8")
    (include / "sub" / "b.h").write_text("void close_it(handle_t h);\nint other(void);\n"
                                         "int shared_var;\n", encoding="utf-8")
    (include / "sub" / "c.h").write_text("void close_it(int ignored);\n", encoding="utf-8")
    (include / "z.h").write_text("void never(void);\n", encoding="utf-8")
    source = tmp_path / "main.c"
    source.write_text("int local(void) { return 0; }\n", encoding="utf-8")
    for wanted in (["open_it", "close_it"], ["close_it"], ["local"], ["open_it", "missing"]):
        compare_protos(tmp_path, [source], [include, tmp_path / "absent"], wanted, False)


# ------------------------------------------------------------------ reports

@pytest.fixture(scope="module")
def corpus_findings():
    findings = []
    for variant in all_variants():
        if variant.expected:
            findings += api.check(variant.config())
        if len(findings) > 300:
            break
    return findings


@pytest.mark.parametrize("format_", ["text", "json", "sarif"])
def test_reports_match(tmp_path, monkeypatch, corpus_findings, format_):
    monkeypatch.setattr(formats, "__version__", "0.0.0")
    input_file = tmp_path / "findings.json"
    input_file.write_text(json.dumps([formats.to_dict(f) for f in corpus_findings], ensure_ascii=False),
                          encoding="utf-8")
    expected = formats.FORMATS[format_](corpus_findings)
    got = run_tool("report", format_, str(input_file))
    if format_ == "sarif":
        assert without_c_rules(json.loads(got)) == json.loads(expected)
        return
    compare(expected, got)


def without_c_rules(sarif: dict) -> dict:
    """The SARIF lists every rule of the catalog; some rules only exist in C (C_ONLY_IDS).
    Drops them and moves each result's ruleIndex to the list without them."""
    run = sarif["runs"][0]
    rules = run["tool"]["driver"]["rules"]
    kept = [i for i, rule in enumerate(rules) if not rule["id"].startswith(C_ONLY_IDS)]
    new_index = {old: new for new, old in enumerate(kept)}
    run["tool"]["driver"]["rules"] = [rules[i] for i in kept]
    for result in run["results"]:
        if "ruleIndex" in result:
            result["ruleIndex"] = new_index[result["ruleIndex"]]
    return sarif
