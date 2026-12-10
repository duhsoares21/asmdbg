"""F7/F8: protocolo da UI desktop (asmdbg serve) sem a janela, contra o crashdemo."""

from __future__ import annotations

import importlib.util
import io
import json
import sys
from pathlib import Path

import pytest

from asmdbg.gdb.mi import find_gdb
from asmdbg.ui.project import SKIP_DIRS, autodetect
from asmdbg.ui.server import Server
from test_frontend import BRICK_SMASH, BRICK_SMASH_LIVE, needs_bricksmash, needs_bricksmash_live
from test_parser import needs_nasm

DEMO = Path(__file__).resolve().parents[1] / "examples" / "crashdemo"
_spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
build = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(build)  # type: ignore[union-attr]
needs_gdb = pytest.mark.skipif(find_gdb() is None or build.find_gcc() is None or sys.platform != "win32",
                               reason="precisa de gdb e gcc MinGW no Windows")


class Capture(io.StringIO):
    def messages(self) -> list[dict]:
        return [json.loads(x) for x in self.getvalue().splitlines() if x.strip()]


def _serve(reqs: list[dict]) -> list[dict]:
    out = Capture()
    reqs = reqs + [{"id": 999, "cmd": "quit"}]
    Server(out=out).serve(io.StringIO("\n".join(json.dumps(r) for r in reqs) + "\n"))
    return out.messages()


def _resp(msgs, rid):
    r = next(m for m in msgs if m.get("id") == rid)
    assert r["ok"], r.get("error")
    return r["result"]


@needs_nasm
def test_server_open_check_source():
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"config": str(DEMO / "asmdbg.toml")}},
        {"id": 2, "cmd": "check"},
        {"id": 3, "cmd": "source", "args": {"path": str(DEMO / "game.asm")}},
        {"id": 4, "cmd": "nao_existe"},
    ])
    assert msgs[0]["event"] == "hello"
    info = _resp(msgs, 1)
    assert any(f.endswith("game.asm") for f in info["files"]) and {"GameLoop", "Step"} <= {f["name"] for f in info["functions"]}
    assert [f["id"] for f in _resp(msgs, 2)["findings"]] == ["STK001"]
    src = _resp(msgs, 3)
    assert 36 in src["code_lines"] and "Step:" in src["text"]
    assert next(m for m in msgs if m.get("id") == 4)["ok"] is False


@needs_nasm
@needs_gdb
def test_server_debug_session(tmp_path):
    exe = build.build(tmp_path / "bad")
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"config": str(DEMO / "asmdbg.toml"), "program": str(exe)}},
        {"id": 2, "cmd": "break_set", "args": {"file": str(DEMO / "game.asm"), "line": 22}},
        {"id": 3, "cmd": "run"},
        {"id": 4, "cmd": "next"},
        {"id": 5, "cmd": "symbol", "args": {"name": "current"}},
        {"id": 6, "cmd": "cont"},
        {"id": 7, "cmd": "cont"},
    ])
    st = _resp(msgs, 3)
    assert st["reason"] == "breakpoint-hit" and st["state"]["location"]["line"] == 22
    assert [f["func"] for f in st["state"]["frames"][:2]] == ["GameLoop", "main"]
    assert any(q["note"].startswith("retorno para main") for q in st["state"]["stack"])
    nxt = _resp(msgs, 4)
    assert nxt["state"]["location"]["line"] == 23  # 'next' por linha .asm passa por cima do call
    sym = _resp(msgs, 5)
    assert sym["size"] == 4 and sym["unit"] == 4 and sym["items"][0]["value"] == 0
    crash = _resp(msgs, 7) if _resp(msgs, 6)["reason"] == "breakpoint-hit" else _resp(msgs, 6)
    assert crash["crashed"] and "STK001" in crash["explanation"]["text"]
    assert any(m.get("event") == "library" for m in msgs)


@needs_bricksmash_live
def test_autodetect_cmake_project():
    det = autodetect(BRICK_SMASH_LIVE)
    cfg = det["cfg"]
    assert det["program"].endswith("BrickSmash.exe")
    # o projeto vivo muda (o usuario cria .asm): compara com os .asm que existem fora das pastas ignoradas
    live = [p for p in BRICK_SMASH_LIVE.rglob("*.asm")
            if not any(part in SKIP_DIRS or part.startswith("cmake-build") for part in p.relative_to(BRICK_SMASH_LIVE).parts)]
    assert len(live) >= 16 and sorted(cfg.sources) == sorted(p.resolve() for p in live)
    assert cfg.defines == ["WIN32"] and cfg.internal_abi == "sysv"
    assert cfg.cwd is not None and cfg.cwd.name == "cmake-build-debug"
    assert any(r.match == "*_sysv" for r in cfg.abi_rules)


@needs_nasm
@needs_bricksmash
def test_autodetect_matches_handwritten_config():
    from asmdbg import api
    from asmdbg.config import ProjectConfig

    toml = ProjectConfig.load(Path(__file__).resolve().parents[1] / "asmdbg.toml", root=BRICK_SMASH)
    auto = autodetect(BRICK_SMASH)["cfg"]
    assert {f.key() for f in api.check(auto)} == {f.key() for f in api.check(toml)}


def test_server_set_program_keeps_breakpoints(tmp_path):
    """O build da UI pode criar o executavel depois do open: set_program troca so o programa."""
    exe = tmp_path / "novo.exe"
    msgs = _serve([
        {"id": 1, "cmd": "break_set", "args": {"file": str(DEMO / "game.asm"), "line": 36}},
        {"id": 2, "cmd": "set_program", "args": {"program": str(exe)}},
        {"id": 3, "cmd": "break_list"},
    ])
    assert _resp(msgs, 2)["program"] == str(exe.resolve())
    assert len(_resp(msgs, 3)["breakpoints"]) == 1


def test_autodetect_ignores_build_files_without_exe(tmp_path):
    """Pasta de build ainda sem executavel: .ninja_log/build.ninja nao podem virar o programa."""
    (tmp_path / "a.asm").write_text("global f\nsection .text\nf:\n    ret\n")
    b = tmp_path / "cmake-build-debug"
    b.mkdir()
    (b / "CMakeCache.txt").write_text("")
    (b / ".ninja_log").write_text("# ninja log v7\n")
    (b / "build.ninja").write_text("")
    assert autodetect(tmp_path)["program"] is None
    (b / "jogo.exe").write_bytes(b"MZ")
    assert autodetect(tmp_path)["program"] == str(b / "jogo.exe")
