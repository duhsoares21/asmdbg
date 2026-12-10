"""Deteccoes do analisador contra o corpus (RED ate a fase que implementa cada ID).

Regra: o conjunto de achados (id, arquivo, linha) tem de ser exatamente o
conjunto de marcadores EXPECT da variante. Variante good = zero achados.
"""

from __future__ import annotations

import pytest

from asmdbg import api
from corpus_lib import all_variants

pytestmark = pytest.mark.detection


def _key(f):
    return (f.id, f.location.file.replace("\\", "/"), f.location.line)


@pytest.mark.parametrize("variant", all_variants(), ids=str)
def test_findings_match_markers(variant):
    findings = api.check(variant.config())
    got = sorted(_key(f) for f in findings)
    want = sorted((e.id, e.file, e.line) for e in variant.expected)
    assert got == want

    by_key = {_key(f): f for f in findings}
    for d in variant.details:
        file, line = variant.label(d["label"])
        f = by_key[(d["id"], file, line)]
        if "chain" in d:
            assert f.chain == d["chain"]
        if "origin" in d:
            assert f.origin is not None
            assert (f.origin.file.replace("\\", "/"), f.origin.line) == variant.label(d["origin"])
        if "related" in d:
            rel = {(r.file.replace("\\", "/"), r.line) for r in f.related}
            for name in d["related"]:
                assert variant.label(name) in rel, f"relacionado @{name} ausente"
