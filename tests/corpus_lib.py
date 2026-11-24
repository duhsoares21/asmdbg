"""Leitura do corpus: casos, variantes e marcadores de expectativa.

Formato (ver docs/CONTINUIDADE.md, secao Corpus):
  tests/corpus/<ID>/case.toml     metadados + [project] + [variants.<nome>]
  marcador no fonte:  ; EXPECT: ID[, ID...] [@rotulo]   (em C: // EXPECT: ...)
  [variants.<nome>] aceita tambem 'markers' (arquivos .inc/.c onde o achado sai, lidos so pelos
  marcadores, nao montados) e 'c_sources' (substitui o c_sources do [project] nesta variante).
"""

from __future__ import annotations

import re
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.config import ProjectConfig

CORPUS = Path(__file__).parent / "corpus"
MARKER = re.compile(r"(?:;|//)\s*EXPECT:\s*(?P<ids>[A-Z]+\d{3}(?:\s*,\s*[A-Z]+\d{3})*)\s*(?:@(?P<label>[\w-]+))?")
LABEL = re.compile(r"(?:^|\s)@([\w-]+)\s*$")


@dataclass(frozen=True)
class Expectation:
    id: str
    file: str  # relativo ao diretorio do caso
    line: int
    label: str | None


@dataclass
class Variant:
    case: "Case"
    name: str
    files: list[str]
    details: list[dict] = field(default_factory=list)
    markers: list[str] = field(default_factory=list)
    c_sources: list[str] | None = None

    @property
    def expected(self) -> list[Expectation]:
        out: list[Expectation] = []
        for rel in self.files + self.markers:
            text = (self.case.dir / rel).read_text(encoding="utf-8")
            for n, line in enumerate(text.splitlines(), 1):
                m = MARKER.search(line)
                if m:
                    for i in re.split(r"\s*,\s*", m["ids"]):
                        out.append(Expectation(i, rel, n, m["label"]))
        return out

    def labels(self) -> dict[str, list[tuple[str, int]]]:
        """Rotulos '@nome' no fim de um comentario (com ou sem EXPECT)."""
        out: dict[str, list[tuple[str, int]]] = {}
        for rel in self.files + self.markers:
            text = (self.case.dir / rel).read_text(encoding="utf-8")
            for n, line in enumerate(text.splitlines(), 1):
                if ";" in line:
                    m = LABEL.search(line.split(";", 1)[1])
                    if m:
                        out.setdefault(m[1], []).append((rel, n))
        return out

    def label(self, name: str) -> tuple[str, int]:
        hits = self.labels().get(name, [])
        assert len(hits) == 1, f"rotulo @{name} ausente ou duplicado em {self}"
        return hits[0]

    def config(self) -> ProjectConfig:
        data = dict(self.case.data.get("project", {}))
        data["sources"] = self.files
        if self.c_sources is not None:
            data["c_sources"] = self.c_sources
        # _shared/wrapper_sysv.c e uma biblioteca comum a todos os casos: cada caso usa so parte dela.
        data["suppress"] = {"../_shared/*:*": "HYG008", **data.get("suppress", {})}
        return ProjectConfig.from_dict(data, self.case.dir)

    def __str__(self) -> str:
        return f"{self.case.id}-{self.name}"


@dataclass
class Case:
    dir: Path
    data: dict

    @property
    def id(self) -> str:
        return self.data["id"]

    @property
    def variants(self) -> list[Variant]:
        return [
            Variant(self, name, list(v["files"]), list(v.get("detail", [])), list(v.get("markers", [])),
                    v.get("c_sources"))
            for name, v in self.data["variants"].items()
        ]


def load_cases() -> list[Case]:
    cases = []
    for toml in sorted(CORPUS.glob("*/case.toml")):
        with toml.open("rb") as f:
            cases.append(Case(toml.parent, tomllib.load(f)))
    return cases


def all_variants() -> list[Variant]:
    return [v for c in load_cases() for v in c.variants]
