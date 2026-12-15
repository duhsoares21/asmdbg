"""Nucleo C (C3/C4) contra o Python no Brick Smash: copia congelada e projeto vivo (so leitura).

Fica fora da copia publica (tools/export_public.py): os demais testes do nucleo cobrem so o corpus
e os exemplos. Usa as mesmas comparacoes de tests/test_core_nasm.py e tests/test_core_analysis.py.
"""
from __future__ import annotations

import tomllib

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.frontend.units import NasmUnit
from test_bricksmash import BRICK_SMASH, BRICK_SMASH_LIVE, needs_bricksmash
from tests.test_core_analysis import (
    FAMILIES,
    NASM,
    check_command,
    check_program,
    check_project,
    check_rules,
    check_whole,
    compare_protos,
    project_wanted,
)
from tests.test_core_base import CMAKE_BIN, REPO, built_core  # noqa: F401 (fixture)
from tests.test_core_nasm import check_unit

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

CONFIG = REPO / "asmdbg.toml"
ROOTS = [r for r in (BRICK_SMASH, BRICK_SMASH_LIVE) if (r / "src").is_dir()]


def settings() -> dict:
    return tomllib.loads(CONFIG.read_text(encoding="utf-8"))


@needs_bricksmash
@pytest.mark.parametrize("fmt,defines", [("win64", ["WIN32"]), ("elf64", [])], ids=["win64", "elf64"])
def test_units_match(fmt, defines, tmp_path):
    for src in sorted((BRICK_SMASH / "src").glob("*.asm")):
        unit = NasmUnit(src, BRICK_SMASH / "cmake-build-debug", fmt, list(defines),
                        [str(BRICK_SMASH / "includes") + "/"], nasm=NASM)
        check_unit(unit, tmp_path)


@needs_bricksmash
def test_project_matches(tmp_path):
    check_project(tmp_path, settings(), BRICK_SMASH)


@pytest.mark.parametrize("root", ROOTS, ids=lambda r: r.name)
def test_program_matches(tmp_path, root):
    check_program(tmp_path, settings(), root)


@pytest.mark.parametrize("family", sorted(FAMILIES))
@pytest.mark.parametrize("root", ROOTS, ids=lambda r: r.name)
def test_rules_match(tmp_path, family, root):
    check_rules(tmp_path, family, settings(), root)


@pytest.mark.parametrize("root", ROOTS, ids=lambda r: r.name)
def test_check_matches(tmp_path, root):
    check_whole(tmp_path, settings(), root)


@needs_bricksmash
def test_check_command_matches(tmp_path):
    check_command(tmp_path, CONFIG, BRICK_SMASH)


@pytest.mark.parametrize("root", ROOTS, ids=lambda r: r.name)
def test_prototypes_match(tmp_path, root):
    config = ProjectConfig.load(CONFIG, root=root)
    for llp64 in (False, True):
        compare_protos(tmp_path, config.c_sources, config.c_include_dirs, project_wanted(config),
                       llp64)
