"""C core, phase C10a (core/analysis/c_compiler): the project's C sources checked by gcc.

asmdbg compiles each C source again with the build's flags plus -Wall -Wextra -fanalyzer and turns
gcc's diagnostics into findings CC001 (warning), CC002 (-fanalyzer) and CC003 (error). The frozen
Python version has no such family, so these tests check behaviour: through `asmdbg check` and the
server (cache, editor texts, function list of the C sources), and freshly generated projects still
open without findings once built.

Skipped without the asmdbg toolchain (gcc comes from it).
"""
from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import BUILD, CMAKE_BIN, REPO, TOOLCHAIN, built_core  # noqa: F401
from tests.test_core_server import exchange

CORE = BUILD / "asmdbg.exe"
ANALYSIS_TOOL = BUILD / "tests" / "analysis_tool.exe"

pytestmark = pytest.mark.skipif(not (TOOLCHAIN / "mingw-16.2.0-r3" / "bin" / "gcc.exe").exists(),
                                reason="asmdbg toolchain not installed")

BUGGY = """\
#include <stdlib.h>
#include <string.h>
#include "util.h"

static int helper(int x) { int unused; return x * 2; }

int leak(int n)
{
    char *p = malloc(n);
    if (p == NULL) return 0;
    free(p);
    return p[0];
}

int main(void)
{
    return helper(2) + leak(3) + util_twice(1);
}
"""

UTIL_H = """\
#include <lib/lib.h>
static inline int util_twice(int a) { return a * 2; }
"""

# A library header outside the project root, with a warning of its own: not the project's.
LIB_H = "static inline int lib_value(void) { int lib_unused; return 1; }\n"


def check(root: Path, *extra: str) -> tuple[int, list[dict]]:
    result = subprocess.run([str(CORE), "check", "--config", str(root / "asmdbg.toml"),
                             "--format", "json", *extra],
                            capture_output=True, text=True, encoding="utf-8")
    assert result.returncode in (0, 1), result.stdout + result.stderr
    return result.returncode, json.loads(result.stdout)["findings"]


def summary(findings: list[dict]) -> set:
    return {(f["id"], f["location"]["file"], f["location"]["line"], f["subject"]) for f in findings}


def project(tmp_path: Path, main: str = BUGGY, toml_extra: str = "") -> Path:
    root = tmp_path / "proj"
    (root / "src").mkdir(parents=True)
    (tmp_path / "lib" / "lib").mkdir(parents=True)
    (tmp_path / "lib" / "lib" / "lib.h").write_text(LIB_H)
    (root / "src" / "main.c").write_text(main)
    (root / "src" / "util.h").write_text(UTIL_H)
    lib = (tmp_path / "lib").as_posix()
    (root / "asmdbg.toml").write_text(
        f'sources = []\nc_sources = ["src/*.c"]\nc_include_dirs = ["{lib}"]\n{toml_extra}')
    return root


# ------------------------------------------------------------------ rules and documents

def test_catalog_rows_match_the_documents():
    catalog = json.loads(subprocess.run([str(ANALYSIS_TOOL), "catalog"], capture_output=True,
                                        text=True, encoding="utf-8").stdout)
    c_rules = {r[0]: r for r in catalog if r[3] == "C10a"}
    assert sorted(c_rules) == ["CC001", "CC002", "CC003"]
    severity = {"error": "erro", "warning": "aviso"}
    regras = (REPO / "docs" / "REGRAS.md").read_text(encoding="utf-8")
    guide = (REPO / "docs" / "GUIA.md").read_text(encoding="utf-8")
    for rule_id, title, sev, _, hint in c_rules.values():
        rows = [[c.strip() for c in line.strip().strip("|").split("|")]
                for line in regras.splitlines() if line.startswith(f"| {rule_id} |")]
        assert len(rows) == 1 and rows[0][1:3] == [severity[sev], title] and rows[0][6] == hint
        assert f"| {rule_id} | {severity[sev]} | {title} | {hint} |" in guide


# ------------------------------------------------------------------ asmdbg check

def test_warnings_analyzer_and_places(tmp_path):
    root = project(tmp_path)
    code, findings = check(root)
    assert code == 1
    got = summary(findings)
    assert ("CC001", "src/main.c", 5, "-Wunused-variable") in got
    assert ("CC002", "src/main.c", 12, "-Wanalyzer-use-after-free") in got
    assert all(f["location"]["file"] == "src/main.c" for f in findings), got   # not lib.h
    by_subject = {f["subject"]: f for f in findings}
    unused = by_subject["-Wunused-variable"]
    assert unused["function"] == "helper" and unused["severity"] == "warning"
    assert unused["message"] == "unused variable 'unused' [-Wunused-variable]"
    after_free = by_subject["-Wanalyzer-use-after-free"]
    assert after_free["function"] == "leak"
    assert {"file": "src/main.c", "line": 11} in after_free["related"]          # freed here
    assert {"file": "src/main.c", "line": 9} in after_free["related"]           # allocated


def test_compile_error_is_cc003(tmp_path):
    root = project(tmp_path, main="int main(void)\n{\n    return nope;\n}\n")
    code, findings = check(root)
    assert code == 1
    errors = [f for f in findings if f["id"] == "CC003"]
    assert errors and errors[0]["location"] == {"file": "src/main.c", "line": 3}
    assert errors[0]["severity"] == "error" and "nope" in errors[0]["message"]


def test_suppress_by_gcc_option(tmp_path):
    root = project(tmp_path, toml_extra='[suppress]\n"src/main.c:-Wunused-variable" = "CC001"\n')
    _, findings = check(root)
    assert "-Wunused-variable" not in {f["subject"] for f in findings}
    assert "-Wanalyzer-use-after-free" in {f["subject"] for f in findings}


def test_build_flags_come_from_compile_commands(tmp_path):
    """The build's -D/-I are used (from cmake-build-debug, which the settings do not name), its
    -Wno-... wins over -Wall, and its -Werror does not turn warnings into errors."""
    main = ("#ifndef FROM_BUILD\n#error not built with the build's flags\n#endif\n"
            "#include <only/in_build.h>\n"
            "static int helper(int x) { int unused; return x; }\n"
            "int main(void) { int i = -1; unsigned u = 1; return helper(IN_BUILD) + (u < i); }\n")
    root = project(tmp_path, main=main)
    include = tmp_path / "inc"
    (include / "only").mkdir(parents=True)
    (include / "only" / "in_build.h").write_text("#define IN_BUILD 1\n")
    build = root / "cmake-build-debug"
    build.mkdir()
    gcc = TOOLCHAIN / "mingw-16.2.0-r3" / "bin" / "gcc.exe"
    source = root / "src" / "main.c"
    command = (f"{gcc} -DFROM_BUILD -I{include} -Werror -Wno-unused-variable -g "
               f"-o CMakeFiles\\x.dir\\src\\main.c.obj -c {source}")
    (build / "compile_commands.json").write_text(json.dumps([
        {"directory": build.as_posix(), "command": command, "file": source.as_posix()}]))
    _, findings = check(root)
    got = summary(findings)
    assert not [f for f in findings if f["id"] == "CC003"], findings
    assert "-Wunused-variable" not in {f["subject"] for f in findings}
    assert ("CC001", "src/main.c", 6, "-Wsign-compare") in got
    assert all(f["severity"] == "warning" for f in findings)


def test_source_outside_the_build_missing_a_library_header_is_left_out(tmp_path):
    root = project(tmp_path, main="#include <SDL3/SDL.h>\nint main(void) { int unused; return 0; }\n")
    code, findings = check(root)
    assert (code, findings) == (0, [])


# ------------------------------------------------------------------ server

def test_server_cache_editor_text_and_headers(tmp_path):
    root = project(tmp_path)
    main = root / "src" / "main.c"
    edited = main.read_text().replace("int main(void)\n{\n", "int main(void)\n{\n    int novo;\n")
    requests = [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "check"},
        {"id": 3, "cmd": "check"},
        {"id": 4, "cmd": "check", "args": {"texts": {str(main): edited}}},
        {"id": 5, "cmd": "check"},
    ]
    answers, _ = exchange("c", requests)
    functions = answers[1]["result"]["functions"]
    assert [(f["name"], Path(f["file"]).name, f["line"]) for f in functions] == [
        ("helper", "main.c", 5), ("leak", "main.c", 7), ("main", "main.c", 15)]
    first = summary(answers[2]["result"]["findings"])
    assert summary(answers[3]["result"]["findings"]) == first
    typed = summary(answers[4]["result"]["findings"])
    assert typed - first == {("CC001", "src/main.c", 17, "-Wunused-variable")}
    assert summary(answers[5]["result"]["findings"]) == first


def test_server_cache_sees_a_changed_header(tmp_path):
    """Same server process: check, change an included header on disk, check again."""
    root = project(tmp_path)
    util = root / "src" / "util.h"
    process = subprocess.Popen([str(CORE), "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               env=dict(os.environ, ASMDBG_NEW_CONSOLE="0"))

    def ask(rid: int, cmd: str, args: dict | None = None) -> dict:
        process.stdin.write((json.dumps({"id": rid, "cmd": cmd, "args": args or {}}) + "\n")
                            .encode())
        process.stdin.flush()
        while True:
            message = json.loads(process.stdout.readline())
            if message.get("id") == rid:
                return message

    try:
        assert ask(1, "open", {"folder": str(root)})["ok"]
        before = summary(ask(2, "check")["result"]["findings"])
        util.write_text(UTIL_H.replace("{ return a * 2; }", "{ int h; return a * 2; }"))
        after = summary(ask(3, "check")["result"]["findings"])
        assert after - before == {("CC001", "src/util.h", 2, "-Wunused-variable")}
    finally:
        process.stdin.close()
        process.wait(30)


# ------------------------------------------------------------------ generated projects

COMBOS = [
    ("asm", "cli", False), ("asm", "cli", True), ("asm", "gui", False), ("asm", "gui", True),
    ("c", "cli", False), ("c", "cli", True), ("c", "gui", True),
    ("only-c", "cli", False), ("only-c", "gui", False),
]


@pytest.mark.parametrize("main,kind,wrapper", COMBOS,
                         ids=[f"{m}-{k}{'-wrapper' if w else ''}" for m, k, w in COMBOS])
def test_generated_projects_build_without_c_findings(tmp_path, main, kind, wrapper):
    """With the build's compile_commands.json (so gcc really sees the C, SDL headers included),
    a freshly generated sample project still opens with zero findings."""
    argv = [str(CORE), "new", "app", "--dir", str(tmp_path), "--platform", "windows",
            "--main", main] + (["--gui"] if kind == "gui" else []) + (["--wrapper"] if wrapper
                                                                       else [])
    assert subprocess.run(argv, capture_output=True).returncode == 0
    root = tmp_path / "app"
    built = subprocess.run([str(CORE), "tools", "build", str(root)], capture_output=True,
                           text=True, encoding="utf-8", errors="replace")
    if built.returncode != 0 and "download" in built.stdout.lower():
        pytest.skip("no network to download SDL3")
    assert built.returncode == 0, built.stdout[-3000:] + built.stderr
    assert list(root.glob("cmake-build-*/compile_commands.json"))
    for has_toml in (True, False):
        if not has_toml:
            (root / "asmdbg.toml").unlink()
        answers, _ = exchange("c", [{"id": 1, "cmd": "open", "args": {"folder": str(root)}},
                                    {"id": 2, "cmd": "check"}])
        assert answers[2]["ok"] and answers[2]["result"]["findings"] == [], answers[2]
        c_functions = [f["name"] for f in answers[1]["result"]["functions"]
                       if f["file"].endswith(".c")]
        assert ("main" in c_functions) == (main != "asm"), answers[1]["result"]["functions"]
