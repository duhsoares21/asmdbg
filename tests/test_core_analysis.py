"""C core, phase C4 (core/analysis): the C static analysis against the Python one (asmdbg/analysis).

core/tests/analysis_tool prints what the C side produced; the same output is built here from the
Python objects, and the two must be identical:
- catalog: every rule with its title, severity, phase and hint;
- project: asmdbg.toml read into the project settings (corpus cases, examples, the Brick Smash
  configuration, and settings that exercise patterns, the .asmdbg/ files and the errors);
- report: the text, JSON and SARIF reports of the corpus findings.

Paths are compared in lower case (Python's resolve() returns the case on disk). Skipped without
the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import json
import subprocess
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.catalog import RULES
from asmdbg.config import ProjectConfig
from asmdbg.report import formats
from corpus_lib import all_variants
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 (fixture)

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")

ANALYSIS_TOOL = BUILD / "tests" / "analysis_tool.exe"
BRICK_SMASH = REPO / "tests" / "fixtures" / "bricksmash_c524549"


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
    expected = [[r.id, r.title, r.severity.value, r.phase, r.hint] for r in RULES.values()]
    compare(dumps(expected), run_tool("catalog"))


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

    files = [(p, p.parent) for p in sorted((REPO / "examples").glob("*/asmdbg.toml"))]
    if (BRICK_SMASH / "src").is_dir():
        files.append((REPO / "asmdbg.toml", BRICK_SMASH))
    return files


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
    compare(expected, run_tool("report", format_, str(input_file)))
