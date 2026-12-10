"""F2: regras de pilha na copia congelada do Brick Smash (tests/fixtures/bricksmash_c524549)."""

from __future__ import annotations

from pathlib import Path

import pytest

from asmdbg.analysis.program import Program
from asmdbg.analysis.stack import check_stack
from asmdbg.config import ProjectConfig
from asmdbg.frontend.symbols import load_unit
from test_bricksmash import BRICK_SMASH, _bricksmash_units, needs_bricksmash
from test_parser import needs_nasm

ROOT = Path(__file__).resolve().parents[1]

# Conferidos a mao no fonte da copia congelada (commit c524549 do Brick Smash).
EXPECTED_STACK = {
    ("STK001", "src/HUD.asm", 55),  # InitText chama TTF_Init_sysv sem ajuste
    ("STK001", "src/HUD.asm", 90),  # PrintError (via LoadFont, que compensa) -> SDL_GetError_sysv
    ("STK001", "src/HUD.asm", 97),  # PrintError (via InitText, sem ajuste) -> SDL_Log_sysv
    ("STK001", "src/input.asm", 57),  # input chama SDL_GetKeyboardState_sysv sem ajuste
    ("STK002", "src/HUD.asm", 90),  # PrintError via InitText: SDL_GetError alinhado por acaso
    ("STK002", "src/audio.asm", 150),  # PlayAudio -> MIX_PlayTrack_sysv
    ("STK002", "src/game.asm", 134),  # LoadLevel (2 calls)
    ("STK002", "src/game.asm", 250),  # Process_Ball (4 calls, um achado por funcao)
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
    f = next(f for f in bs_findings if f.key() == ("STK001", "src/HUD.asm", 97))
    assert f.chain == ["main", "create_window", "InitText", "PrintError", "SDL_Log_sysv"]
    assert (f.origin.file, f.origin.line) == ("src/HUD.asm", 63)  # InitText chama PrintError sem ajuste
    g = next(f for f in bs_findings if f.key() == ("STK002", "src/audio.asm", 150))
    assert ("src/ball.asm", 456) in {(r.file, r.line) for r in g.related}
    pb = next(f for f in bs_findings if f.key() == ("STK002", "src/game.asm", 250))
    assert {(r.file, r.line) for r in pb.related} == {("src/game.asm", n) for n in (302, 251, 252, 253)}
