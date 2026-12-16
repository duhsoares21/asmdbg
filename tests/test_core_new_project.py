"""C core, phase C8b (core/toolchain/new_project): `asmdbg-core new` and the server's new_project
against `asmdbg new` and asmdbg/newproject.py.

Every option combination is created by both and the trees must be identical byte for byte, with
the same lines printed; validation errors, git and the server answers too. Projects without asm
(NEW_PROJECT_ONLY_C, offered by the wizard in phase C9) have no Python counterpart: they are
created through toolchain_tool, built with the asmdbg toolchain and run.

Deliberate differences: the message of a missing argument (as in test_core_server) and of a file
that cannot be written (the OS message, not Python's).

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import itertools
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from asmdbg.newproject import NewProjectOptions, create
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 - builds core/
from tests.test_core_server import compare

CORE = BUILD / "asmdbg-core.exe"
TOOL = BUILD / "tests" / "toolchain_tool.exe"
PYTHON = Path(sys.executable)

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")

PLATFORMS = {"windows": ("windows",), "linux": ("linux",), "both": ("windows", "linux")}


def run(argv: list, cwd: Path = REPO) -> subprocess.CompletedProcess:
    env = dict(os.environ, PYTHONPATH=str(REPO), PYTHONIOENCODING="utf-8")
    result = subprocess.run([str(a) for a in argv], capture_output=True, cwd=str(cwd), env=env)
    result.stdout = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
    result.stderr = result.stderr.decode("utf-8", "replace").replace("\r\n", "\n")
    return result


def tree(root: Path) -> dict[str, bytes]:
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in sorted(root.rglob("*"))
            if p.is_file() and ".git" not in p.relative_to(root).parts}


def combinations() -> list[dict]:
    """Every combination the wizard and the command line can ask for."""
    out = []
    for kind, plat, main, wrapper, sample, pinc, toml in itertools.product(
            ("cli", "gui"), PLATFORMS, ("asm", "c"), (False, True), (True, False), (False, True),
            (True, False)):
        out.append(dict(kind=kind, platform=plat, main=main, wrapper=wrapper, sample=sample,
                        platform_inc=pinc, toml=toml))
    for kind, sample in itertools.product(("com", "exe"), (True, False)):
        out.append(dict(kind=kind, platform="both", main="asm", wrapper=False, sample=sample,
                        platform_inc=False, toml=True))
    return out


def cli_args(c: dict) -> list[str]:
    args = ["--platform", c["platform"], "--main", c["main"]]
    args += ["--wrapper"] * c["wrapper"] + ["--no-sample"] * (not c["sample"])
    args += ["--platform-inc"] * c["platform_inc"] + ["--no-toml"] * (not c["toml"])
    return args + ([f"--{c['kind']}"] if c["kind"] != "cli" else [])


def test_every_combination_matches_python(tmp_path):
    combos = combinations()
    assert len(combos) == 196
    for i, c in enumerate(combos):
        name = f"p{i}"
        info = create(NewProjectOptions(
            name=name, location=tmp_path / "py", platforms=PLATFORMS[c["platform"]],
            main_lang=c["main"], wrapper=c["wrapper"], sample=c["sample"],
            platform_inc=c["platform_inc"], toml=c["toml"], kind=c["kind"]))
        result = run([CORE, "new", name, "--dir", tmp_path / "c", *cli_args(c)])
        assert result.returncode == 0, (c, result.stderr)
        expected = [f"projeto criado em {tmp_path / 'c' / name}"]
        expected += [f"  {f}" for f in info["files"]]
        assert result.stdout.splitlines() == expected, c
        assert tree(tmp_path / "c" / name) == tree(Path(info["root"])), c


def test_command_line_errors_match_python(tmp_path):
    (tmp_path / "busy").mkdir()
    (tmp_path / "busy" / "x.txt").write_text("x")
    for args in (["busy"], ["1x"], ["a b", "--com"], ["busy", "--exe", "--gui"]):
        expected = run([PYTHON, "-m", "asmdbg", "new", *args, "--dir", tmp_path])
        actual = run([CORE, "new", *args, "--dir", tmp_path])
        assert expected.returncode == actual.returncode == 2, args
        assert actual.stderr == expected.stderr, args
        assert actual.stdout == expected.stdout == "", args
    for args in ([], ["x", "--platform", "mac"], ["x", "--main", "rust"], ["x", "--dir"],
                 ["x", "y"], ["x", "--unknown"]):
        assert run([PYTHON, "-m", "asmdbg", "new", *args]).returncode == 2, args
        actual = run([CORE, "new", *args])
        assert actual.returncode == 2 and "usage:" in actual.stderr, args
    assert not any(p.name in ("x", "y") for p in REPO.iterdir())


@pytest.mark.skipif(shutil.which("git") is None, reason="git not found")
def test_git_init(tmp_path):
    expected = run([PYTHON, "-m", "asmdbg", "new", "g", "--git", "--dir", tmp_path / "py"])
    actual = run([CORE, "new", "g", "--git", "--dir", tmp_path / "c"])
    assert actual.returncode == expected.returncode == 0
    assert actual.stdout.replace(str(tmp_path / "c"), "D") == \
        expected.stdout.replace(str(tmp_path / "py"), "D")
    assert actual.stdout.splitlines()[-1] == "repositorio git criado"
    assert (tmp_path / "c" / "g" / ".git" / "HEAD").is_file()


def test_server_new_project(tmp_path):
    base = tmp_path / "projects"

    def clean():
        shutil.rmtree(base, ignore_errors=True)
        (base / "busy").mkdir(parents=True)
        (base / "busy" / "x.txt").write_text("x")

    def request(i, **args):
        full = dict(name=f"s{i}", location=str(base), platforms=["windows", "linux"])
        full.update(args)
        return {"id": i, "cmd": "new_project", "args": full}

    requests = [
        request(1),
        request(2, main_lang="c", wrapper=True, sample=False, git=False, toml=False),
        request(3, kind="gui", platforms=["windows"], platform_inc=True),
        request(4, kind="com", platforms=[]),
        request(5, kind="exe", sample=False),
        request(6, location=str(base).replace("\\", "/") + "/./sub/"),
        request(7, name="busy"),
        request(8, name="9x", platforms=[], main_lang="rust", kind="tui"),
        request(9, platforms=["windows", "mac"]),
        request(10, kind="gui", platforms=["linux"], main_lang="c", wrapper=True),
        {"id": 11, "cmd": "open", "args": {"folder": str(base / "s1")}},
        {"id": 12, "cmd": "check"},
    ]
    actual = compare(requests, prepare=clean)
    assert actual[1]["ok"] and actual[1]["result"]["main"] == str(base / "s1" / "src" / "main.asm")
    assert actual[6]["result"]["root"] == str(base / "sub" / "s6")
    assert "nao esta vazia" in actual[7]["error"] and actual[8]["error"].count(";") == 3
    assert actual[12]["result"]["findings"] == []


# ------------------------------------------------------------------ projects without asm

def only_c(location: Path, name: str, kind: str, platform: str, sample: bool) -> Path:
    result = run([TOOL, "new-only-c", location, name, kind, platform,
                  "sample" if sample else "blank"])
    assert result.returncode == 0, result.stderr
    return location / name


def test_only_c_files(tmp_path):
    root = only_c(tmp_path, "puro", "cli", "both", True)
    files = tree(root)
    assert sorted(files) == [".gitignore", "CMakeLists.txt", "asmdbg.toml", "src/main.c"]
    cmake = files["CMakeLists.txt"].decode()
    assert "project(puro LANGUAGES C)" in cmake and "NASM" not in cmake and ".asm" not in cmake
    assert "if(NOT WIN32 AND NOT (UNIX AND NOT APPLE))" in cmake
    assert 'puts("Ola do C!");' in files["src/main.c"].decode()
    assert files["asmdbg.toml"].decode().endswith(
        'sources = []\nc_sources = ["src/**/*.c"]\nentry_points = ["main"]\n')
    blank = tree(only_c(tmp_path, "vazio", "gui", "windows", False))
    assert blank["src/main.c"] == b"" and b"SDL3::SDL3" in blank["CMakeLists.txt"]
    assert b'"este projeto foi criado so para Windows"' in blank["CMakeLists.txt"]
    linux = tree(only_c(tmp_path, "lin", "gui", "linux", True))["CMakeLists.txt"].decode()
    assert "mingw" not in linux and "find_package(SDL3 CONFIG QUIET)" in linux


def build(root: Path) -> subprocess.CompletedProcess:
    return run([CORE, "tools", "build", root])


@pytest.mark.parametrize("sample", [True, False], ids=["sample", "blank"])
def test_only_c_cli_builds_and_runs(tmp_path, sample):
    root = only_c(tmp_path, "puro", "cli", "both", sample)
    if not sample:
        (root / "src" / "main.c").write_text("int main(void)\n{\n    return 0;\n}\n")
    result = build(root)
    assert result.returncode == 0, result.stdout + result.stderr
    folder = Path(result.stdout.splitlines()[-1].removeprefix("pasta de build: "))
    ran = run([folder / "puro.exe"])
    assert ran.returncode == 0 and ran.stdout == ("Ola do C!\n" if sample else "")


def test_only_c_gui_builds_and_opens_window(tmp_path):
    from tests.test_newproject import WINDOW_PROBE

    root = only_c(tmp_path, "janela", "gui", "both", True)
    result = build(root)
    if result.returncode != 0 and "download" in result.stdout.lower():
        pytest.skip("no network to download SDL3")
    assert result.returncode == 0, result.stdout[-3000:] + result.stderr
    folder = Path(result.stdout.splitlines()[-1].removeprefix("pasta de build: "))
    assert (folder / "SDL3.dll").is_file()
    probe = run([PYTHON, "-c", WINDOW_PROBE, folder / "janela.exe", "asmdbg + SDL3"])
    assert probe.stdout.strip() == "window=True exit=0", probe.stdout + probe.stderr


def wsl_ready() -> bool:
    if shutil.which("wsl") is None:
        return False
    result = subprocess.run(["wsl", "-d", "archlinux", "--", "bash", "-lc",
                             "command -v cmake ninja gcc"], capture_output=True)
    return result.returncode == 0


@pytest.mark.skipif(not wsl_ready(), reason="no WSL archlinux with cmake/ninja/gcc")
def test_only_c_cli_builds_in_wsl(tmp_path):
    """Linux side (a check, not a feature): builds without warnings and runs."""
    root = only_c(tmp_path, "lin", "cli", "both", True)
    path = "/mnt/" + str(root)[0].lower() + str(root)[2:].replace("\\", "/")
    script = (f"rm -rf /tmp/c8b && cmake -S '{path}' -B /tmp/c8b -G Ninja >/dev/null && "
              "cmake --build /tmp/c8b 2>&1 | grep -ci warn; /tmp/c8b/lin")
    result = subprocess.run(["wsl", "-d", "archlinux", "--", "bash", "-lc", script],
                            capture_output=True, text=True, timeout=300)
    assert result.stdout.split() == ["0", "Ola", "do", "C!"], result.stdout + result.stderr
