"""Supressao pela UI (arquivo .asmdbg/suppress.toml) e recarga do projeto depois de mexer em arquivos."""

from __future__ import annotations

import tomllib
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.config import SUPPRESS_FILE, ProjectConfig, write_local_suppress
from test_parser import needs_nasm
from asmdbg.ui.server import Server
from test_server import Capture, _resp, _serve

SRC = """bits 64
default rel
global main
section .data
    unused dq 1
section .text
main:
    xor eax, eax
    ret
"""


def _project(tmp_path: Path) -> Path:
    (tmp_path / "main.asm").write_text(SRC, encoding="utf-8")
    return tmp_path


def _cfg(root: Path, **extra) -> ProjectConfig:
    return ProjectConfig.from_dict({"sources": ["main.asm"], "default_abi": "sysv", **extra}, root)


def _hyg006(findings):
    return [f for f in findings if f["id"] == "HYG006"]


@needs_nasm
def test_local_file_suppresses_and_keep_suppressed_marks_the_key(tmp_path):
    root = _project(tmp_path)
    assert [f.id for f in api.check(_cfg(root))] == ["HYG006"]
    write_local_suppress(root, {"main.asm:unused": "HYG006"})
    cfg = _cfg(root)
    assert cfg.suppress_local == {"main.asm:unused": "HYG006"}
    assert api.check(cfg) == []
    kept = api.check(cfg, keep_suppressed=True)
    assert [(f.id, f.suppressed) for f in kept] == [("HYG006", "main.asm:unused")]


@needs_nasm
def test_config_and_local_suppress_are_merged(tmp_path):
    root = _project(tmp_path)
    write_local_suppress(root, {"main.asm:*": "REG001"})
    cfg = _cfg(root, suppress={"main.asm:*": "HYG006"})
    assert set(api._ids(cfg.suppress["main.asm:*"])) == {"HYG006", "REG001"}
    assert cfg.suppress_config == {"main.asm:*": "HYG006"}
    assert api.check(cfg) == []


def test_write_local_suppress_round_trips_quotes_and_backslashes(tmp_path):
    keys = {'src/a "b".asm:x': "HYG006", "src\\c.asm:*": "HYG006,REG001"}
    write_local_suppress(tmp_path, keys)
    data = tomllib.loads((tmp_path / SUPPRESS_FILE).read_text(encoding="utf-8"))
    assert data["suppress"] == keys
    write_local_suppress(tmp_path, {})
    assert tomllib.loads((tmp_path / SUPPRESS_FILE).read_text(encoding="utf-8")).get("suppress", {}) == {}


@needs_nasm
def test_server_suppress_add_and_remove(tmp_path):
    root = _project(tmp_path)
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "check"},
        {"id": 3, "cmd": "suppress", "args": {"key": "main.asm:unused", "rule": "HYG006"}},
        {"id": 4, "cmd": "suppress", "args": {"key": "main.asm:unused", "rule": "HYG006", "remove": True}},
    ])
    before = _hyg006(_resp(msgs, 2)["findings"])
    assert len(before) == 1 and before[0]["suppressed"] is None
    added = _hyg006(_resp(msgs, 3)["findings"])
    assert added[0]["suppressed"] == "main.asm:unused" and added[0]["suppressed_local"] is True
    removed = _hyg006(_resp(msgs, 4)["findings"])
    assert removed[0]["suppressed"] is None
    data = tomllib.loads((root / SUPPRESS_FILE).read_text(encoding="utf-8"))
    assert data.get("suppress", {}) == {}


@needs_nasm
def test_server_suppress_keeps_other_ids_of_the_same_key(tmp_path):
    root = _project(tmp_path)
    write_local_suppress(root, {"main.asm:*": "REG001"})
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "suppress", "args": {"key": "main.asm:*", "rule": "HYG006"}},
        {"id": 3, "cmd": "suppress", "args": {"key": "main.asm:*", "rule": "REG001", "remove": True}},
    ])
    _resp(msgs, 2)
    _resp(msgs, 3)
    data = tomllib.loads((root / SUPPRESS_FILE).read_text(encoding="utf-8"))
    assert data["suppress"] == {"main.asm:*": "HYG006"}


@needs_nasm
def test_server_suppress_errors(tmp_path):
    root = _project(tmp_path)
    (root / "asmdbg.toml").write_text('sources = ["main.asm"]\n[suppress]\n"main.asm:unused" = "HYG006"\n',
                                      encoding="utf-8")
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "suppress", "args": {"key": "main.asm:unused", "rule": "NAOEXISTE"}},
        {"id": 3, "cmd": "suppress", "args": {"key": "sem-dois-pontos", "rule": "HYG006"}},
        {"id": 4, "cmd": "suppress", "args": {"key": "main.asm:unused", "rule": "HYG006", "remove": True}},
        {"id": 5, "cmd": "check"},
    ])
    errors = {m["id"]: m.get("error", "") for m in msgs if m.get("ok") is False}
    assert "NAOEXISTE" in errors[2]
    assert "arquivo:alvo" in errors[3]
    assert "asmdbg.toml" in errors[4]
    f = _hyg006(_resp(msgs, 5)["findings"])
    assert f[0]["suppressed"] == "main.asm:unused" and f[0]["suppressed_local"] is False
    assert not (root / SUPPRESS_FILE).exists()


@needs_nasm
def test_server_reload_sees_new_file_and_keeps_breakpoints(tmp_path):
    root = _project(tmp_path)
    out = Capture()
    srv = Server(out=out)
    srv._handle({"id": 1, "cmd": "open", "args": {"folder": str(root)}})
    srv._handle({"id": 2, "cmd": "break_set", "args": {"file": str(root / "main.asm"), "line": 8}})
    (root / "util.asm").write_text("bits 64\nglobal helper\nsection .text\nhelper:\n    ret\n", encoding="utf-8")
    srv._handle({"id": 3, "cmd": "reload"})
    srv._handle({"id": 4, "cmd": "break_list"})
    msgs = out.messages()
    assert [Path(f).name for f in _resp(msgs, 1)["files"]] == ["main.asm"]
    info = _resp(msgs, 3)
    assert sorted(Path(f).name for f in info["files"]) == ["main.asm", "util.asm"]
    assert any(fn["name"] == "helper" for fn in info["functions"])
    assert [b["line"] for b in _resp(msgs, 4)["breakpoints"]] == [8]
