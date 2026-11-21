"""Ponto de entrada programatico do analisador estatico."""

from __future__ import annotations

from asmdbg.config import ProjectConfig
from asmdbg.findings import Finding


def _suppressed(cfg: ProjectConfig, f: Finding) -> bool:
    """[suppress] "arquivo:simbolo" = "ID" (ou "ID1,ID2"); simbolo = funcao do achado ou '*'."""
    for key, ids in cfg.suppress.items():
        file, _, sym = key.rpartition(":")
        if file != f.location.file:
            continue
        if sym not in ("*", f.function or ""):
            continue
        if f.id in {s.strip() for s in str(ids).split(",")}:
            return True
    return False


def check(config: ProjectConfig) -> list[Finding]:
    """Analisa o projeto e devolve os achados (ordem: arquivo, linha, id)."""
    from asmdbg.analysis.program import Program
    from asmdbg.analysis.stack import check_stack
    from asmdbg.analysis.hygiene import check_hygiene
    from asmdbg.analysis.memory import check_memory
    from asmdbg.analysis.values import check_values, project_protos

    prog = Program(config)
    protos = project_protos(prog)
    findings: list[Finding] = []
    findings += check_stack(prog)
    findings += check_values(prog, protos)
    findings += check_memory(prog)
    findings += check_hygiene(prog, protos)
    findings = [f for f in findings if not _suppressed(config, f)]
    findings.sort(key=lambda f: (f.location.file, f.location.line, f.id))
    return findings
