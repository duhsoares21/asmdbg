"""Regressao contra a copia congelada do projeto de jogo de referencia (so no repositorio local).

Fica fora da copia publica (tools/export_public.py), junto com tests/fixtures/bricksmash_c524549 e o
asmdbg.toml da raiz. Sem a copia, os testes pulam.
"""

from __future__ import annotations

import os
import re
import tomllib
from collections import Counter
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.analysis.program import Program
from asmdbg.analysis.values import ValueAnalysis
from asmdbg.config import ProjectConfig
from asmdbg.frontend.preprocess import preprocess
from asmdbg.frontend.symbols import load_unit
from asmdbg.frontend.units import NasmUnit
from asmdbg.ui.project import SKIP_DIRS, autodetect
from test_frontend import check_mapping, needs_nasm
from test_parser import _check_unit

ROOT = Path(__file__).resolve().parents[1]



# ------------------------------------------------------------------ de test_frontend.py

# Copia congelada do Brick Smash (commit c524549, antes das correcoes do usuario): base de
# regressao estavel. O projeto vivo muda e hoje nao tem achados; so os testes que precisam do
# executavel compilado (autodetect) usam BRICK_SMASH_LIVE.
BRICK_SMASH = Path(os.environ.get("ASMDBG_BRICKSMASH", Path(__file__).parent / "fixtures" / "bricksmash_c524549"))
needs_bricksmash = pytest.mark.skipif(not (BRICK_SMASH / "src").is_dir(), reason="Brick Smash ausente")
BRICK_SMASH_LIVE = Path(os.environ.get("ASMDBG_BRICKSMASH_LIVE", "C:/Users/edusc/Documents/ASM/Brick Smash"))
needs_bricksmash_live = pytest.mark.skipif(not (BRICK_SMASH_LIVE / "src").is_dir(), reason="Brick Smash ausente")


def _bricksmash_units(fmt: str, defines: list[str]) -> list[NasmUnit]:
    # Espelha o CMakeLists.txt (-I includes/, -DWIN32 no Windows). O compile_commands.json
    # do Brick Smash esta desatualizado (ver CONTINUIDADE.md), por isso nao e usado aqui.
    return [
        NasmUnit(src, BRICK_SMASH / "cmake-build-debug", fmt, defines, [str(BRICK_SMASH / "includes") + "/"])
        for src in sorted((BRICK_SMASH / "src").glob("*.asm"))
    ]


@needs_nasm
@needs_bricksmash
@pytest.mark.parametrize("fmt,defines", [("win64", ["WIN32"]), ("elf64", [])], ids=["win64", "elf64"])
def test_bricksmash_mapping(fmt, defines):
    units = _bricksmash_units(fmt, defines)
    assert len(units) == 16
    for unit in units:
        assert check_mapping(preprocess(unit)) == [], unit.source.name


@needs_nasm
@needs_bricksmash
def test_bricksmash_macro_sites():
    unit = next(u for u in _bricksmash_units("win64", ["WIN32"]) if u.source.name == "score.asm")
    pp = preprocess(unit)
    src = unit.source.read_text(encoding="utf-8").splitlines()
    expected = sorted(n for n, s in enumerate(src, 1) if re.search(r"\bSDL_(FRECT|COLOR)\b", s) and not s.lstrip().startswith("%"))
    sites = sorted({ln.site.line for ln in pp.code_lines() if ln.site != ln.pos and ln.site.file == unit.source})
    assert sites == expected


@needs_nasm
@needs_bricksmash
def test_bricksmash_every_invocation_has_its_expansion():
    """Cada chamada de %macro (ex.: LEVEL_BRICK em linhas seguidas) recebe a propria expansao."""
    for unit in _bricksmash_units("win64", ["WIN32"]):
        pp = preprocess(unit)
        sites: dict[tuple[Path, int], int] = {}
        for ln in pp.code_lines():
            if ln.site != ln.pos:
                key = (ln.site.file, ln.site.line)
                sites[key] = sites.get(key, 0) + 1
        assert set(sites) == pp.scan.invocations, unit.source.name
        if unit.source.name == "game.asm":
            level1 = sorted(n for f, n in sites if f.name == "level_1.inc")
            assert level1[:6] == [15, 16, 17, 18, 19, 20]
            assert all(sites[k] == 5 for k in sites if k[0].name.startswith("level_"))  # 5 x dd por tijolo


# ------------------------------------------------------------------ de test_parser.py

@needs_nasm
@needs_bricksmash
@pytest.mark.parametrize("fmt,defines", [("win64", ["WIN32"]), ("elf64", [])], ids=["win64", "elf64"])
def test_bricksmash_symbols_match_object(fmt, defines, tmp_path):
    units = _bricksmash_units(fmt, defines)
    assert len(units) == 16
    problems = {}
    for unit in units:
        p = _check_unit(unit, tmp_path)  # objeto so em tmp_path, nunca na arvore do Brick Smash
        if p:
            problems[unit.source.name] = p
    assert problems == {}


@needs_nasm
@needs_bricksmash
def test_bricksmash_known_symbols():
    unit = next(u for u in _bricksmash_units("win64", ["WIN32"]) if u.source.name == "game.asm")
    t = load_unit(unit)
    cl = t.symbols["current_level"]
    assert (cl.section, cl.unit, cl.size) == (".data", 4, 4)  # dd: MEM004 em 'inc [current_level]'
    assert t.symbols["total_balls"].kind == "extern"
    bm = t.strucs["BrickMaterial"]
    assert bm.size == 20 and (bm.fields["color"].offset, bm.fields["color"].size, bm.fields["color"].unit) == (16, 4, 1)
    assert t.constant("BRICK_HIT_POINTS") == 5
    assert t.symbols["level_1_bricks"].site.file.name == "level_1.inc"


# ------------------------------------------------------------------ de test_report.py

@pytest.fixture(scope="module")
def bs_all():
    cfg = ProjectConfig.load(ROOT / "asmdbg.toml", root=BRICK_SMASH)
    return api.check(cfg)


@needs_nasm
@needs_bricksmash
def test_bricksmash_full_check(bs_all):
    counts = Counter(f.id for f in bs_all)
    assert counts == {"STK001": 4, "STK002": 5, "STK004": 11, "ABI001": 3, "ABI002": 4, "ABI004": 1, "PRT004": 1,
                      "MEM001": 1, "MEM002": 4, "MEM004": 40, "HYG001": 7, "HYG002": 1, "HYG003": 30, "HYG004": 3,
                      "HYG005": 1,
                      # regras R2, todas conferidas no fonte da copia
                      # RES002: so TTF_Font (TTF_Quit nao fecha fontes); MIX_Quit libera mixer/track/audio
                      "CFG003": 3, "CFG004": 3, "FLAGS002": 2, "REG001": 5, "RET001": 1, "RES001": 1, "RES002": 1,
                      "MEM011": 3, "HYG006": 22, "HYG007": 1, "HYG008": 11, "INC001": 4, "INC002": 1,
                      # S1: os 6 'section .rodata' (no win64 viram secao de codigo); os levels caem em .data
                      # porque materials.inc declara section .data antes deles (sem SEC002)
                      "SEC001": 6}
    keys = {f.key() for f in bs_all}
    for k in [("HYG001", "src/render.asm", 27), ("HYG003", "src/HUD.asm", 12), ("HYG001", "src/HUD.asm", 16),
              ("MEM004", "src/game.asm", 273), ("MEM004", "src/ball_animation.asm", 49), ("HYG001", "src/window.asm", 82),
              ("HYG004", "src/audio.asm", 62), ("HYG005", "src/ball.asm", 230), ("MEM001", "src/score.asm", 16),
              ("RET001", "src/audio.asm", 139), ("MEM011", "src/ball.asm", 851), ("FLAGS002", "src/ball.asm", 556),
              ("CFG003", "src/audio.asm", 155), ("RES001", "src/window.asm", 194), ("INC002", "includes/materials.inc", 8),
              ("HYG008", "wrapper/wrapper_sysv.c", 87), ("REG001", "src/ball.asm", 106),
              ("SEC001", "src/main_menu.asm", 8)]:
        assert k in keys, k

@needs_nasm
@needs_bricksmash
def test_bricksmash_suppress(bs_all):
    cfg = ProjectConfig.load(ROOT / "asmdbg.toml", root=BRICK_SMASH)
    cfg.suppress = {"src/ball.asm:Ball_Paddle_Collision": "STK004", "src/game.asm:*": "MEM004,HYG003"}
    got = api.check(cfg)
    gone = [f for f in bs_all if (f.id == "STK004" and f.function == "Ball_Paddle_Collision")
            or (f.location.file == "src/game.asm" and f.id in ("MEM004", "HYG003"))]
    assert len(gone) == 7 + 3 + 1
    assert len(got) == len(bs_all) - len(gone)
    cfg.suppress = {"src/ball.asm:Continue": "STK004"}  # pelo label alvo: os 11 saltos para Continue
    assert not [f for f in api.check(cfg) if f.id == "STK004"]


# ------------------------------------------------------------------ de test_server.py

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


# ------------------------------------------------------------------ de test_values.py

@pytest.fixture(scope="module")
def bs_values():
    cfg = ProjectConfig.from_dict(tomllib.loads((ROOT / "asmdbg.toml").read_text(encoding="utf-8")), BRICK_SMASH)
    prog = Program(cfg, [load_unit(u) for u in _bricksmash_units("win64", ["WIN32"])])
    va = ValueAnalysis(prog)
    return va, va.run()


EXPECTED_VALUES = {
    ("ABI001", "src/ball_animation.asm", 32),  # ebx
    ("ABI001", "src/brick.asm", 78),  # r12
    ("ABI001", "src/main.asm", 18),  # main (Win64): rsi/rdi destruidos pelo codigo SysV de create_window
    ("ABI004", "src/main.asm", 18),  # idem xmm6-15
    ("ABI002", "src/ball.asm", 808),  # rdx (destruido por PlayAudio) passado a UpdateHiScore
    ("ABI002", "src/HUD.asm", 94),  # 'xor rsi, rax' le rsi depois de SDL_GetError
    ("PRT004", "src/HUD.asm", 76),  # ponteiro de TTF_OpenFont testado so em AL
    ("ABI002", "src/audio.asm", 134),  # rdi/rsi (argumentos de SDL_Log) destruidos por SDL_GetError
    ("RET001", "src/audio.asm", 139),  # LoadAudio: caminho de erro devolve o lixo de SDL_Log em rax
}

@needs_nasm
@needs_bricksmash
def test_bricksmash_value_findings(bs_values):
    va, findings = bs_values
    assert {f.key() for f in findings} == EXPECTED_VALUES
    assert "TTF_OpenFont_sysv" in va.protos.funcs  # wrapper real lido


@needs_nasm
@needs_bricksmash
def test_bricksmash_inferred_types(bs_values):
    va, _ = bs_values
    renderer = next(t for (u, n), t in va.content.items() if n == "renderer" and u is not None)
    assert (renderer.base, renderer.level) == ("SDL_Renderer", 1)  # lea r9, [renderer] -> SDL_Renderer**
