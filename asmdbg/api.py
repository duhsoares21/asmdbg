"""Ponto de entrada programatico do analisador estatico."""

from __future__ import annotations

from asmdbg.config import ProjectConfig
from asmdbg.findings import Finding


def check(config: ProjectConfig) -> list[Finding]:
    """Analisa o projeto e devolve os achados (ordem: arquivo, linha, id)."""
    raise NotImplementedError("analisador ainda nao implementado (F1-F4)")
