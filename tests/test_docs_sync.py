"""A especificacao (docs/REGRAS.md), o guia (docs/GUIA.md) e o corpus tem de acompanhar o catalogo.

Falha quando uma regra e criada, removida ou renomeada em asmdbg/catalog.py sem atualizar os
documentos, ou quando a tabela de corpus do REGRAS.md nao confere com os marcadores EXPECT.
"""

from __future__ import annotations

import re
from collections import Counter
from pathlib import Path

from asmdbg.catalog import RULES, Severity
from corpus_lib import load_cases

ROOT = Path(__file__).resolve().parents[1]
REGRAS = ROOT / "docs" / "REGRAS.md"
SEV = {Severity.ERROR: "erro", Severity.WARNING: "aviso"}
ID = re.compile(r"^[A-Z]+\d{3}$")
# Rules only the C version has (CC*, phase C10a; LOOP001, phase FX5b). The frozen Python catalog
# has none; tests/test_core_c_compiler.py and test_core_loop_counter.py check their rows.
C_ONLY = re.compile(r"^(CC|LOOP)\d{3}$")
C_ONLY_COUNT = 4


def _section(text: str, title: str) -> str:
    start = text.index(f"\n## {title}\n")
    nxt = text.find("\n## ", start + 1)
    return text[start: nxt if nxt != -1 else len(text)]


def _rows(text: str) -> list[list[str]]:
    out = []
    for line in text.splitlines():
        if line.startswith("|"):
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            if cells and ID.match(cells[0]) and not C_ONLY.match(cells[0]):
                out.append(cells)
    return out


def test_regras_table_matches_catalog():
    rows = _rows(_section(REGRAS.read_text(encoding="utf-8"), "Regras"))
    ids = [r[0] for r in rows]
    assert sorted(ids) == sorted(RULES) and len(ids) == len(set(ids)), "tabela Regras != catalogo"
    for cells in rows:
        rule = RULES[cells[0]]
        assert cells[1] == SEV[rule.severity], f"{rule.id}: severidade"
        assert cells[2] == rule.title, f"{rule.id}: titulo difere do catalogo"
        assert all(cells[3:6]), f"{rule.id}: definicao/onde reporta/limites vazios"
        assert len(cells) == 7 and cells[6] == rule.hint, f"{rule.id}: 'Como corrigir' difere do catalogo"


def test_guide_table_matches_catalog():
    guide = (ROOT / "docs" / "GUIA.md").read_text(encoding="utf-8")
    rows = _rows(guide)
    assert {r[0]: (r[1], r[2], r[3]) for r in rows} == {r.id: (SEV[r.severity], r.title, r.hint) for r in RULES.values()}
    assert f"({len(RULES) + C_ONLY_COUNT} regras" in guide


def test_every_rule_has_actionable_hint():
    for r in RULES.values():
        assert len(r.hint) > 20 and r.hint.endswith("."), f"{r.id}: orientacao de correcao ausente ou incompleta"


def test_regras_corpus_table_matches_markers():
    rows = {r[0]: r for r in _rows(_section(REGRAS.read_text(encoding="utf-8"), "Corpus"))}
    cases = {c.id: c for c in load_cases()}
    assert sorted(rows) == sorted(cases), "tabela Corpus != casos em tests/corpus"
    for cid, cells in rows.items():
        want: Counter = Counter()
        for m in re.finditer(r"\b([A-Z]+\d{3})\b(?: ×(\d+))?", cells[1]):
            want[m.group(1)] += int(m.group(2) or 1)
        bad = next(v for v in cases[cid].variants if v.name == "bad")
        assert Counter(e.id for e in bad.expected) == want, f"{cid}: contagem da variante bad"
