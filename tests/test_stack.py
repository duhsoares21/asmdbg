"""F2: regras de pilha no Brick Smash atual (achados conhecidos, sem falsos positivos)."""

from __future__ import annotations

from pathlib import Path

import pytest

from asmdbg.analysis.program import Program
from asmdbg.analysis.stack import check_stack
from asmdbg.config import ProjectConfig
from asmdbg.frontend.symbols import load_unit
from test_frontend import BRICK_SMASH, _bricksmash_units, needs_bricksmash
from test_parser import needs_nasm

ROOT = Path(__file__).resolve().parents[1]

# Conferidos a mao no fonte (ver CONTINUIDADE.md, achados conhecidos).
EXPECTED_STACK = {
    ("STK001", "src/HUD.asm", 215),  # UpdateText <- UpdateHiScore chamado sem ajuste (ball.asm:812)
    ("STK001", "src/score.asm", 164),  # IntToString, mesma cadeia
    ("STK001", "src/input.asm", 57),  # input chama SDL_GetKeyboardState_sysv sem ajuste
    ("STK002", "src/audio.asm", 150),  # PlayAudio -> MIX_PlayTrack_sysv
    ("STK002", "src/game.asm", 254),  # Process_Ball (GameLoop chama sem ajuste)
    ("STK002", "src/game.asm", 255),
    ("STK002", "src/game.asm", 256),
    ("STK002", "src/game.asm", 257),
    ("STK002", "src/powerup.asm", 43),
    *(("STK004", "src/ball.asm", n) for n in (136, 193, 255, 308, 334, 343, 359, 374, 389, 491, 517)),  # Continue
}


@pytest.fixture(scope="module")
def bs_findings():
    cfg = ProjectConfig.load(ROOT / "asmdbg.toml")
    cfg.root = BRICK_SMASH
    prog = Program(cfg, [load_unit(u) for u in _bricksmash_units("win64", ["WIN32"])])
    return check_stack(prog)


@needs_nasm
@needs_bricksmash
def test_bricksmash_stack_findings(bs_findings):
    assert {f.key() for f in bs_findings} == EXPECTED_STACK


@needs_nasm
@needs_bricksmash
def test_bricksmash_crash_chain(bs_findings):
    f = next(f for f in bs_findings if f.key() == ("STK001", "src/HUD.asm", 215))
    assert f.chain == ["main", "create_window", "GameLoop", "Process_Ball", "Ball_Brick_Collision",
                       "UpdateHiScore", "UpdateText", "TTF_SetTextString_sysv"]
    assert (f.origin.file, f.origin.line) == ("src/ball.asm", 812)
    g = next(f for f in bs_findings if f.key() == ("STK002", "src/audio.asm", 150))
    assert ("src/ball.asm", 456) in {(r.file, r.line) for r in g.related}
