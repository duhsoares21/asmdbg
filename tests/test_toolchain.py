"""P1: ferramentas proprias (download com SHA256, extracao, configure/build)."""

from __future__ import annotations

import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

import pytest

from asmdbg import toolchain
from asmdbg.toolchain import cmakebuild, packages, toolset
from asmdbg.toolchain.packages import Package, ToolchainError

REPO = Path(__file__).resolve().parents[1]
DEMO = REPO / "examples" / "crashdemo"
CLEAN_PATH = os.pathsep.join([r"C:\Windows\System32", r"C:\Windows"])


def _zip(path: Path, files: dict[str, bytes]) -> tuple[str, str]:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as zf:
        for name, data in files.items():
            zf.writestr(name, data)
    path.write_bytes(buf.getvalue())
    return path.as_uri(), hashlib.sha256(buf.getvalue()).hexdigest()


def _pkg(tmp_path: Path, key: str, files: dict[str, bytes], tools: dict[str, str], strip: str = "", **kw) -> Package:
    url, sha = _zip(tmp_path / f"{key}.zip", files)
    base = dict(key=key, title=key, version="1.0", url=url, sha256=sha, size=1, strip=strip, tools=tools,
                bin_dirs=("bin",), license="MIT", license_url="x", source_url="y")
    base.update(kw)
    return Package(**base)


@pytest.fixture
def fake_env(tmp_path, monkeypatch):
    root = tmp_path / "toolchain"
    monkeypatch.setenv("ASMDBG_TOOLCHAIN_DIR", str(root))
    return root


@pytest.fixture
def fake_packages(tmp_path, fake_env, monkeypatch):
    pk = {
        "mingw": _pkg(tmp_path, "mingw", {"mingw64/bin/gcc.exe": b"g", "mingw64/bin/gdb.exe": b"d",
                                          "mingw64/bin/cmake.exe": b"skip", "mingw64/share/doc/x": b"skip"},
                      {"gcc": "bin/gcc.exe", "gdb": "bin/gdb.exe"}, strip="mingw64/",
                      exclude=("bin/cmake.exe", "share/doc/"), license_files=("bin/gcc.exe",)),
        "cmake": _pkg(tmp_path, "cmake", {"c/bin/cmake.exe": b"c"}, {"cmake": "bin/cmake.exe"}, strip="c/"),
        "ninja": _pkg(tmp_path, "ninja", {"ninja.exe": b"n"}, {"ninja": "ninja.exe"}, bin_dirs=(".",)),
        "nasm": _pkg(tmp_path, "nasm", {"nasm-9/nasm.exe": b"a"}, {"nasm": "nasm.exe"}, strip="nasm-9/", bin_dirs=(".",)),
    }
    monkeypatch.setattr(packages, "PACKAGES", pk)
    monkeypatch.setattr(toolset, "PACKAGES", pk)
    return pk


def test_pinned_catalog():
    pk = packages.PACKAGES
    assert set(pk) == {"mingw", "cmake", "ninja", "nasm"}
    for p in pk.values():
        assert p.url.startswith("https://") and len(p.sha256) == 64 and p.size > 0 and p.source_url.startswith("https://")
    tools = [t for p in pk.values() for t in p.tools]
    assert sorted(tools) == sorted(toolset.TOOLS)
    # o pacote do MinGW nao instala cmake/ninja/nasm proprios (os oficiais vem nos outros pacotes)
    assert {"bin/cmake.exe", "bin/ninja.exe", "bin/nasm.exe"} <= set(pk["mingw"].exclude)
    assert any("gcc-16.2.0" in c for c in pk["mingw"].components) and any("GDB" in c for c in pk["mingw"].components)


def test_install_extract_and_resolve(fake_packages, fake_env):
    events = []
    ts = toolchain.resolve()
    assert not ts.ready and ts.missing == list(toolset.TOOLS) and ts.missing_packages == ["mingw", "cmake", "ninja", "nasm"]
    assert toolchain.install(progress=events.append) == ["mingw", "cmake", "ninja", "nasm"]
    m = fake_env / "mingw-1.0"
    assert (m / "bin" / "gcc.exe").read_bytes() == b"g" and not (m / "bin" / "cmake.exe").exists()
    assert not (m / "share").exists()
    assert json.loads((m / packages.MARKER).read_text())["sha256"] == fake_packages["mingw"].sha256
    assert not list((fake_env / "downloads").glob("*.zip"))                  # zip apagado depois da extracao
    assert {e["phase"] for e in events} >= {"download", "extract", "done"}
    readme = (fake_env / "licenses" / "README.txt").read_text()
    assert "mingw 1.0" in readme and "source:  y" in readme and (fake_env / "licenses" / "mingw-gcc.exe").exists()
    ts = toolchain.resolve()
    assert ts.ready and ts.get("nasm") == str(fake_env / "nasm-1.0" / "nasm.exe")
    assert ts.bin_dirs[0] == m / "bin"
    env = ts.env({"PATH": r"C:\x"})
    assert env["PATH"].split(os.pathsep)[0] == str(m / "bin") and env["PATH"].endswith(r"C:\x")
    assert toolchain.install() == []                                         # ja instalado: nada


def test_install_rejects_bad_sha_and_zip_slip(tmp_path, fake_packages, fake_env, monkeypatch):
    bad = Package(**{**fake_packages["ninja"].__dict__, "sha256": "0" * 64})
    monkeypatch.setitem(packages.PACKAGES, "ninja", bad)
    with pytest.raises(ToolchainError, match="SHA256"):
        toolchain.install(["ninja"])
    assert not (fake_env / "ninja-1.0").exists() and not list((fake_env / "downloads").glob("*.part"))
    evil = _pkg(tmp_path, "evil", {"../../escape.exe": b"x", "ninja.exe": b"n"}, {"ninja": "ninja.exe"})
    monkeypatch.setitem(packages.PACKAGES, "ninja", evil)
    with pytest.raises(ToolchainError, match="fora da pasta"):
        toolchain.install(["ninja"])
    assert not (tmp_path / "escape.exe").exists()
    missing = _pkg(tmp_path, "miss", {"other.exe": b"x"}, {"ninja": "ninja.exe"})
    monkeypatch.setitem(packages.PACKAGES, "ninja", missing)
    with pytest.raises(ToolchainError, match="faltam ninja.exe"):
        toolchain.install(["ninja"])
    assert not packages.is_installed(missing)


def _cache(d: Path, gcc: str, ninja: str, nasm: str | None = None) -> None:
    d.mkdir(parents=True, exist_ok=True)
    lines = ["# comment", "//doc", f"CMAKE_C_COMPILER:FILEPATH={gcc}", f"CMAKE_MAKE_PROGRAM:FILEPATH={ninja}"]
    if nasm:
        lines.append(f"CMAKE_ASM_NASM_COMPILER:FILEPATH={nasm}")
    (d / "CMakeCache.txt").write_text("\n".join(lines))


def test_build_dir_choice(tmp_path, fake_packages, fake_env):
    toolchain.install()
    ts = toolchain.resolve()
    root = tmp_path / "proj"
    root.mkdir()
    assert cmakebuild.build_dir_for(root, ts) == (root / "cmake-build-debug", False)
    _cache(root / "cmake-build-debug", ts.get("gcc"), ts.get("ninja"), ts.get("nasm"))
    assert cmakebuild.build_dir_for(root, ts) == (root / "cmake-build-debug", True)
    # pasta de outra IDE (outro compilador): o asmdbg nao mexe nela e usa a propria
    _cache(root / "cmake-build-debug", r"C:\OutraIDE\bin\mingw\bin\gcc.exe", r"C:\OutraIDE\ninja.exe")
    assert cmakebuild.build_dir_for(root, ts) == (root / "cmake-build-asmdbg", False)
    _cache(root / "cmake-build-asmdbg", ts.get("gcc"), ts.get("ninja"))
    assert cmakebuild.build_dir_for(root, ts) == (root / "cmake-build-asmdbg", True)
    assert cmakebuild.read_cache(root / "cmake-build-asmdbg")["CMAKE_C_COMPILER"] == ts.get("gcc")


def test_build_dir_per_build_type(tmp_path, fake_packages, fake_env):
    toolchain.install()
    ts = toolchain.resolve()
    root = tmp_path / "proj"
    root.mkdir()
    assert cmakebuild.build_dir_for(root, ts, "Release") == (root / "cmake-build-release", False)
    _cache(root / "cmake-build-release", ts.get("gcc"), ts.get("ninja"), ts.get("nasm"))
    (root / "cmake-build-release" / "CMakeCache.txt").write_text(
        (root / "cmake-build-release" / "CMakeCache.txt").read_text() + "\nCMAKE_BUILD_TYPE:STRING=Release\n")
    assert cmakebuild.build_dir_for(root, ts, "Release") == (root / "cmake-build-release", True)
    assert cmakebuild.build_dir_for(root, ts, "Debug") == (root / "cmake-build-debug", False)
    # a pasta Debug configurada como Release nao serve para Debug
    _cache(root / "cmake-build-debug", ts.get("gcc"), ts.get("ninja"), ts.get("nasm"))
    (root / "cmake-build-debug" / "CMakeCache.txt").write_text(
        (root / "cmake-build-debug" / "CMakeCache.txt").read_text() + "\nCMAKE_BUILD_TYPE:STRING=Release\n")
    assert cmakebuild.build_dir_for(root, ts, "Debug") == (root / "cmake-build-asmdbg", False)
    with pytest.raises(ValueError, match="Debug ou Release"):
        cmakebuild.configure(root, ts, build_type="Fast")


@pytest.mark.skipif(shutil.which("nasm") is None, reason="precisa de nasm")
def test_server_build_type_persists(tmp_path, fake_env):
    from asmdbg.config import read_local_run
    from asmdbg.ui.server import Server

    proj = tmp_path / "p"
    proj.mkdir()
    (proj / "CMakeLists.txt").write_text("project(x C)")
    (proj / "a.asm").write_text("section .text\nglobal main\nmain:\n    ret\n")
    (proj / "asmdbg.toml").write_text('sources = ["a.asm"]\nargs = ["x"]\ndefault_abi = "win64"\ninternal_abi = "win64"\n')
    srv = Server(out=io.StringIO())
    srv.cmd_open(config=str(proj / "asmdbg.toml"))
    st = srv.cmd_build_type("Release")
    assert st["project"]["build_type"] == "Release"
    assert read_local_run(proj) == {"args": ["x"], "build_type": "Release"}
    srv2 = Server(out=io.StringIO())
    srv2.cmd_open(config=str(proj / "asmdbg.toml"))
    assert srv2.config.build_type == "Release" and srv2.cmd_tools_status()["project"]["build_type"] == "Release"
    srv2.cmd_run_settings(args=["y"], workdir="", save=True)
    assert read_local_run(proj)["build_type"] == "Release"            # salvar argumentos nao perde a configuracao
    with pytest.raises(ValueError):
        srv2.cmd_build_type("Fast")


def test_cli_and_server_status(fake_packages, fake_env, tmp_path):
    from asmdbg.cli import main
    from asmdbg.ui.server import Server

    assert main(["tools", "status"]) == 1
    toolchain.install()
    assert main(["tools", "status", "--json"]) == 0
    root = tmp_path / "p"
    root.mkdir()
    (root / "CMakeLists.txt").write_text("project(x C)")
    st = Server(out=io.StringIO()).cmd_tools_status(str(root))
    assert st["ready"] and st["project"] == {"root": str(root), "has_cmake": True, "build_type": "Debug",
                                              "build_dir": str(root / "cmake-build-debug"), "configured": False}
    assert st["path_prefix"].split(os.pathsep)[0] == str(fake_env / "mingw-1.0" / "bin")
    assert [r["tool"] for r in st["tools"]] == list(toolset.TOOLS)


def test_open_without_nasm_lists_sources(tmp_path, fake_env, monkeypatch):
    """Sem ferramentas ainda: o projeto abre (fontes listadas) e a mensagem diz como baixar o NASM."""
    from test_server import _resp, _serve

    monkeypatch.setenv("PATH", CLEAN_PATH)
    proj = _copy_demo(tmp_path / "crashdemo")
    msgs = _serve([{"id": 1, "cmd": "open", "args": {"folder": str(proj)}}, {"id": 2, "cmd": "check"}])
    info = _resp(msgs, 1)
    assert {Path(f).name for f in info["files"]} == {"game.asm", "main.c"} and info["functions"] == []
    assert any("NASM nao encontrado" in n and "asmdbg tools install" in n for n in info["notes"])
    err = next(m for m in msgs if m.get("id") == 2)
    assert err["ok"] is False and "NASM nao encontrado" in err["error"]


# ---------------------------------------------------------------- ferramentas reais (instaladas)

def _real_toolset():
    if sys.platform != "win32":
        pytest.skip("so Windows")
    ts = toolchain.resolve()
    if not ts.ready:
        pytest.skip("ferramentas nao instaladas (rode 'asmdbg tools install')")
    return ts


@pytest.fixture
def clean_env(monkeypatch):
    """Conta sem ferramentas no PATH: so o Windows."""
    monkeypatch.setenv("PATH", CLEAN_PATH)
    monkeypatch.delenv("ASMDBG_GDB", raising=False)
    monkeypatch.delenv("ASMDBG_TOOLCHAIN_DIR", raising=False)


def _copy_demo(dst: Path) -> Path:
    shutil.copytree(DEMO, dst, ignore=shutil.ignore_patterns("build", "__pycache__", "cmake-build-*"))
    return dst


def test_real_own_tools_build_and_debug_crashdemo(tmp_path, clean_env):
    """Criterio da P1: sem nada no PATH, configura, compila e depura o crashdemo."""
    ts = _real_toolset()
    assert shutil.which("gcc") is None and shutil.which("gdb") is None and shutil.which("cmake") is None
    proj = _copy_demo(tmp_path / "crashdemo")
    r = subprocess.run([sys.executable, "-m", "asmdbg", "tools", "build", str(proj)], cwd=REPO, capture_output=True,
                       text=True, env={**os.environ, "PYTHONPATH": str(REPO)})
    assert r.returncode == 0, r.stdout + r.stderr
    assert "-G Ninja" in r.stdout and "Linking C executable crashdemo.exe" in r.stdout
    bd, ok = cmakebuild.build_dir_for(proj, ts)
    assert ok and bd == proj / "cmake-build-debug" and (bd / "compile_commands.json").is_file()

    from asmdbg.gdb.mi import find_gdb
    from test_server import _resp, _serve

    assert find_gdb() == ts.get("gdb")
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"folder": str(proj)}},
        {"id": 2, "cmd": "tools_status"},
        {"id": 3, "cmd": "break_set", "args": {"file": str(proj / "game.asm"), "line": 22}},
        {"id": 4, "cmd": "run"},
        {"id": 5, "cmd": "cont"},
        {"id": 6, "cmd": "cont"},
    ])
    info = _resp(msgs, 1)
    assert info["program"] == str(bd / "crashdemo.exe")
    st = _resp(msgs, 2)
    assert st["project"]["configured"] and st["project"]["build_dir"] == str(bd)
    hit = _resp(msgs, 4)
    assert hit["reason"] == "breakpoint-hit" and hit["state"]["location"]["line"] == 22
    crash = _resp(msgs, 6) if _resp(msgs, 5)["reason"] == "breakpoint-hit" else _resp(msgs, 5)
    assert crash["crashed"] and "STK001" in crash["explanation"]["text"]


def test_rcwrap_parse():
    from asmdbg.toolchain.rcwrap import parse
    cpp, other, pos = parse(["-O", "coff", "-DA=1", "-D", "B", "-I", "C:/a b/inc", "-IC:/c", "--include-dir=C:/d e",
                             "--use-temp-file", "x.rc", "x.obj"])
    assert cpp == [("def", "A=1"), ("def", "B"), ("inc", "C:/a b/inc"), ("inc", "C:/c"), ("inc", "C:/d e")]
    assert other == ["-O", "coff", "--use-temp-file"] and pos == ["x.rc", "x.obj"]


def test_vendored_sdl_ttf_detection(tmp_path):
    assert not cmakebuild.vendored_sdl_ttf(tmp_path)
    (tmp_path / "external/SDL_ttf/external").mkdir(parents=True)
    assert not cmakebuild.vendored_sdl_ttf(tmp_path)          # submodulos do FreeType nao baixados
    ft = tmp_path / "external/SDL_ttf/external/freetype"
    ft.mkdir()
    (ft / "CMakeLists.txt").write_text("")
    assert cmakebuild.vendored_sdl_ttf(tmp_path)


def test_real_rc_with_spaces_in_paths(tmp_path):
    """O windres quebra -I com espaco; a regra do asmdbg (rcwrap.py) compila mesmo assim."""
    ts = _real_toolset()
    proj = tmp_path / "pasta com espaco"
    (proj / "inc dir").mkdir(parents=True)
    (proj / "inc dir" / "versao.h").write_text("#define VERSAO 7\n")
    (proj / "app.rc").write_text('#include "versao.h"\n1 VERSIONINFO\nFILEVERSION VERSAO,0,0,0\nBEGIN\nEND\n')
    (proj / "main.c").write_text("int main(void) { return 0; }\n")
    (proj / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\nproject(rcteste LANGUAGES C RC)\n"
        "add_executable(rcteste main.c app.rc)\n"
        'target_include_directories(rcteste PRIVATE "${CMAKE_SOURCE_DIR}/inc dir")\n')
    windres = cmakebuild._sibling(ts.get("gcc"), "windres")
    plain = subprocess.run([windres, "-O", "coff", "-I", str(proj / "inc dir"), str(proj / "app.rc"),
                            str(tmp_path / "a.o")], env=ts.env(), capture_output=True, text=True)
    assert plain.returncode != 0                              # o defeito que o rcwrap contorna
    lines: list[str] = []
    bd = cmakebuild.build(proj, ts, out=lines.append)
    assert (bd / "rcteste.exe").is_file(), "\n".join(lines[-20:])
    assert cmakebuild.matches(bd, ts, "Debug")
