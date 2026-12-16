"""F6: verificador de alinhamento em runtime contra a analise estatica (mesmos casos).

Monta o caso STK001-bad do corpus (cadeia de um crash real) num executavel
de verdade (wrapper C do corpus + main) e compara as violacoes vistas em runtime com o que
a F2 encontrou estaticamente.
"""

from __future__ import annotations

import importlib.util
import os
import subprocess
import sys
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.analysis.program import Program
from asmdbg.analysis.stack import stack_model
from asmdbg.config import ProjectConfig
from asmdbg.gdb.mi import find_gdb
from corpus_lib import all_variants
from test_parser import needs_nasm

DEMO = Path(__file__).resolve().parents[1] / "examples" / "crashdemo"
_spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
build = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(build)  # type: ignore[union-attr]

needs_gdb = pytest.mark.skipif(find_gdb() is None or build.find_gcc() is None or sys.platform != "win32",
                               reason="precisa de gdb e gcc MinGW no Windows")

MAIN_C = "extern void GameLoop(void);\nint main(void) { GameLoop(); return 0; }\n"


def _build_variant(variant, out: Path) -> Path:
    out.mkdir(parents=True, exist_ok=True)
    gcc = build.find_gcc()
    env = dict(os.environ)
    env["PATH"] = str(Path(gcc).parent) + os.pathsep + env.get("PATH", "")
    objs = []
    for rel in variant.files:
        src = (variant.case.dir / rel).resolve()
        obj = out / (src.stem + ".obj")
        subprocess.run(["nasm", "-f", "win64", "-I" + str(variant.case.dir / "../_shared") + "/", "-o", str(obj), str(src)],
                       check=True, cwd=variant.case.dir)
        objs.append(str(obj))
    (out / "main.c").write_text(MAIN_C, encoding="utf-8")
    exe = out / "stk.exe"
    wrapper = variant.case.dir / "../_shared/wrapper_sysv.c"
    subprocess.run([gcc, "-O1", "-o", str(exe), str(out / "main.c"), str(wrapper), *objs], check=True, env=env)
    return exe


@needs_nasm
@needs_gdb
def test_runtime_alignment_matches_static(tmp_path):
    from asmdbg.gdb.aligncheck import AlignmentChecker
    from asmdbg.gdb.session import Session

    variant = next(v for v in all_variants() if str(v) == "STK001-bad")
    cfg = variant.config()
    exe = _build_variant(variant, tmp_path)
    static = api.check(cfg)
    want_calls = {(f.location.file, f.location.line) for f in static if f.id == "STK001"}
    prog = Program(cfg)
    sm = stack_model(prog)
    want_entries = {k.name for (k, e) in sm.contexts if e != 8}

    s = Session(exe, config=cfg)
    try:
        checker = AlignmentChecker(s)
        end = checker.run()
    finally:
        s.close()
    got_calls = {(v.file, v.line) for v in checker.violations if v.kind == "call"}
    got_entries = {v.func for v in checker.violations if v.kind == "entry"}
    assert want_entries == {"Process_Orb", "AddScore", "UpdateScore", "UpdateText"}
    if getattr(end, "signal", None) is None:
        assert got_calls == want_calls
        assert got_entries == want_entries
    else:
        # o desalinhamento derrubou o programa antes do fim (depende da CRT: o sprintf da UCRT do
        # MinGW do asmdbg usa SSE alinhado e cai no IntToString; o MinGW antigo do CLion passava).
        # Tudo o que o runtime viu ate o crash tem de ter sido apontado pela analise estatica.
        assert got_calls and got_calls <= want_calls, (got_calls, want_calls)
        assert got_entries and got_entries <= want_entries, (got_entries, want_entries)
        last_call = [v for v in checker.violations if v.kind == "call"][-1]
        assert (last_call.file, last_call.line) in want_calls


@needs_nasm
@needs_gdb
def test_typed_watchpoint(tmp_path):
    from asmdbg.gdb.aligncheck import watch_symbol
    from asmdbg.gdb.session import Session

    exe = build.build(tmp_path / "ok", fixed=True)
    # o mapa .asm sai do fonte do build: com o fonte do exemplo (que tem o bug) o mapa nao confere
    # com o executavel e e recusado
    config = ProjectConfig.from_dict({"sources": ["game.asm"], "entry_points": ["main"], "default_abi": "win64",
                                      "internal_abi": "win64", "c_sources": [str(DEMO / "main.c")]}, exe.parent)
    s = Session(exe, config=config)
    try:
        s.start()
        num, expr = watch_symbol(s, "current")
        assert expr.startswith("*(unsigned int*)")  # resd 1 -> 4 bytes
        st = s.cont()
        assert st.reason == "watchpoint-trigger"
        line = s.asm_line(st.addr - 1) or s.asm_line(st.addr)
        assert line is not None and line.site.file.name == "game.asm"
        assert st.raw.get("value", {}).get("new") is not None
    finally:
        s.close()
