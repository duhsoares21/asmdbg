"""F4: regras MEM/HYG no Brick Smash, CLI e relatorios (texto, JSON, SARIF)."""

from __future__ import annotations

import json
from collections import Counter
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.cli import main
from asmdbg.config import ProjectConfig
from asmdbg.report.formats import to_sarif
from corpus_lib import all_variants
from test_frontend import BRICK_SMASH, needs_bricksmash
from test_parser import needs_nasm

ROOT = Path(__file__).resolve().parents[1]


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

@needs_nasm
def test_cli_exit_codes_and_formats(tmp_path, capsys):
    bad = next(v for v in all_variants() if str(v) == "MEM002-bad")
    good = next(v for v in all_variants() if str(v) == "MEM002-good")
    toml = tmp_path / "asmdbg.toml"
    toml.write_text(f'sources = ["{(bad.case.dir / "bad.asm").as_posix()}"]\ndefault_abi = "win64"\n'
                    '[suppress]\n"*:lives" = "HYG006"\n', encoding="utf-8")  # dado do recorte
    assert main(["check", "--config", str(toml)]) == 1
    out = capsys.readouterr().out
    assert "MEM002" in out and "2 achado(s)" in out
    assert main(["check", "--config", str(toml), "--format", "json", "-o", str(tmp_path / "r.json")]) == 1
    data = json.loads((tmp_path / "r.json").read_text(encoding="utf-8"))
    assert [f["id"] for f in data["findings"]] == ["MEM002", "MEM002"]
    toml.write_text(f'sources = ["{(good.case.dir / "good.asm").as_posix()}"]\ndefault_abi = "win64"\n'
                    '[suppress]\n"*:lives" = "HYG006"\n', encoding="utf-8")
    assert main(["check", "--config", str(toml)]) == 0
    assert main(["check", "--config", str(tmp_path / "nao_existe.toml")]) == 2


@needs_nasm
def test_sarif_structure():
    v = next(v for v in all_variants() if str(v) == "STK001-bad")
    findings = api.check(v.config())
    doc = json.loads(to_sarif(findings))
    assert doc["version"] == "2.1.0"
    run = doc["runs"][0]
    rule_ids = [r["id"] for r in run["tool"]["driver"]["rules"]]
    for res in run["results"]:
        assert rule_ids[res["ruleIndex"]] == res["ruleId"]
        loc = res["locations"][0]["physicalLocation"]
        assert loc["artifactLocation"]["uri"].endswith(".asm") and loc["region"]["startLine"] > 0
        assert res["level"] in ("error", "warning")
    stk1 = [r for r in run["results"] if r["ruleId"] == "STK001"]
    assert stk1 and all("relatedLocations" in r for r in stk1)  # origem
