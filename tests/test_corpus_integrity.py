"""Integridade do corpus (deve ficar GREEN desde a F0)."""

from __future__ import annotations

import shutil
import subprocess

import pytest

from asmdbg.catalog import RULES
from corpus_lib import CORPUS, all_variants, load_cases

CASES = load_cases()
VARIANTS = all_variants()


def test_every_rule_has_a_case():
    assert sorted(c.id for c in CASES) == sorted(RULES)


@pytest.mark.parametrize("case", CASES, ids=lambda c: c.id)
def test_case_metadata(case):
    assert case.dir.name == case.id
    for key in ("title", "origin"):
        assert case.data.get(key), f"{key} ausente"
    assert {"bad", "good"} <= set(case.data["variants"]), "precisa das variantes bad e good"


@pytest.mark.parametrize("variant", VARIANTS, ids=str)
def test_markers(variant):
    ids = {e.id for e in variant.expected}
    assert ids <= set(RULES), f"IDs fora do catalogo: {ids - set(RULES)}"
    if variant.name == "bad":
        assert variant.case.id in ids, "variante bad sem marcador do proprio ID"
    if variant.name == "good":
        assert not ids, "variante good deve ter zero achados"
    for d in variant.details:
        assert d["id"] in RULES
        for name in [d["label"], *([d["origin"]] if "origin" in d else []), *d.get("related", [])]:
            variant.label(name)


@pytest.mark.parametrize("variant", VARIANTS, ids=str)
def test_config_loads(variant):
    cfg = variant.config()
    for p in [*cfg.sources, *cfg.c_sources, *cfg.include_dirs]:
        assert p.exists(), p


NASM = shutil.which("nasm")


@pytest.mark.skipif(NASM is None, reason="nasm nao encontrado no PATH")
@pytest.mark.parametrize("fmt", ["win64", "elf64"])
@pytest.mark.parametrize("variant", VARIANTS, ids=str)
def test_assembles(variant, fmt, tmp_path):
    cfg = variant.config()
    if cfg.is_com:   # DOS .COM (X5): imagem crua de 16 bits, so monta com -f bin
        if fmt != "win64":
            pytest.skip("DOS .COM: montado uma vez, com -f bin")
        fmt = "bin"
    for src in cfg.sources:
        cmd = [NASM, "-f", fmt, "-o", str(tmp_path / (src.stem + ".o"))]
        cmd += [f"-D{d}" for d in cfg.defines]
        cmd += [f"-I{p}/" for p in cfg.include_dirs]
        cmd.append(str(src))
        r = subprocess.run(cmd, capture_output=True, text=True)
        assert r.returncode == 0, f"{src.relative_to(CORPUS)}: {r.stderr}"
