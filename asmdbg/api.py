"""Ponto de entrada programatico do analisador estatico."""

from __future__ import annotations

import fnmatch

from asmdbg.catalog import RULES
from asmdbg.config import ProjectConfig
from asmdbg.findings import Finding


def _suppressed(cfg: ProjectConfig, f: Finding) -> bool:
    return suppression_of(cfg, f) is not None


def suppression_of(cfg: ProjectConfig, f: Finding) -> str | None:
    """Chave do [suppress] que suprime o achado, ou None.

    [suppress] "arquivo:alvo" = "ID" (ou "ID1,ID2").

    arquivo: caminho relativo a raiz (aceita glob fnmatch). alvo: '*', numero de linha, funcao
    do achado ou objeto do achado (registrador, extern, label, simbolo: Finding.subject; quando o
    achado agrupa varios, como ABI001 'rsi,rdi', basta um deles).
    """
    for key, ids in cfg.suppress.items():
        file, _, target = key.rpartition(":")
        if not fnmatch.fnmatchcase(f.location.file, file):
            continue
        subjects = (f.subject or "").split(",")
        if target != "*" and target != str(f.location.line) and target != f.function and target not in subjects:
            continue
        if f.id in _ids(ids):
            return key
    return None


def _ids(value) -> set[str]:
    return {s.strip() for s in str(value).split(",") if s.strip()}


def validate_suppress(cfg: ProjectConfig) -> None:
    """Supressao com ID inexistente ou chave sem ':' nao suprime nada em silencio: e erro."""
    for key, ids in cfg.suppress.items():
        if ":" not in key:
            raise ValueError(f"[suppress] chave invalida {key!r}: use \"arquivo:alvo\"")
        unknown = _ids(ids) - set(RULES)
        if unknown:
            raise ValueError(f"[suppress] {key!r}: ID desconhecido {sorted(unknown)}")


# regras que valem num projeto DOS .COM (alem das de higiene/includes)
COM_SECTION_RULES = {"BLD001"}


def check(config: ProjectConfig, keep_suppressed: bool = False) -> list[Finding]:
    """Analisa o projeto e devolve os achados (ordem: arquivo, linha, id).

    keep_suppressed: devolve tambem os suprimidos, com Finding.suppressed = chave do [suppress].
    """
    from asmdbg.analysis.program import Program
    from asmdbg.analysis.stack import check_stack
    from asmdbg.analysis.hygiene import check_hygiene
    from asmdbg.analysis.memory import check_memory
    from asmdbg.analysis.values import check_values, project_protos
    from asmdbg.analysis.flow_rules import check_flags, check_direction_flag, check_decided_branches
    from asmdbg.analysis.cfg_rules import check_cfg
    from asmdbg.analysis.liveness import check_liveness
    from asmdbg.analysis.resources import check_resources
    from asmdbg.analysis.sections import check_sections

    prog = Program(config)
    validate_suppress(config)
    protos = project_protos(prog)
    findings: list[Finding] = []
    if config.is_dos:
        # DOS .COM (16 bits): as regras de pilha, ABI, fluxo e memoria descrevem x86-64 (alinhamento de
        # 16 bytes, shadow space, Win64/SysV, fim de funcao sem saber que INT 21h/4Ch encerra). So ficam
        # as que nao dependem de arquitetura: higiene/includes e a montagem real (BLD001 com -f bin).
        # SEC001/SEC002 tambem ficam de fora: falam das secoes de um objeto win64/elf64 (dados na .text
        # viram codigo executavel); um .COM e uma imagem crua, onde dados junto do codigo sao o normal.
        # X5: regras proprias de DOS (INT 21h, pilha de 16 bits, saida do programa, segmentos).
        from asmdbg.analysis.dos_rules import check_dos
        findings += check_dos(prog, exe=config.is_exe)
        findings += check_hygiene(prog, protos)
        findings += [f for f in check_sections(prog) if f.id in COM_SECTION_RULES]
        return _finish(config, findings, keep_suppressed)
    findings += check_stack(prog)
    findings += check_flags(prog)
    findings += check_decided_branches(prog)
    findings += check_direction_flag(prog)
    findings += check_cfg(prog)
    findings += check_values(prog, protos)
    findings += check_liveness(prog, protos)
    findings += check_resources(prog, protos)
    findings += check_memory(prog)
    findings += check_hygiene(prog, protos)
    findings += check_sections(prog)
    return _finish(config, findings, keep_suppressed)


def _finish(config: ProjectConfig, findings: list[Finding], keep_suppressed: bool) -> list[Finding]:
    for f in findings:
        f.suppressed = suppression_of(config, f)
    if not keep_suppressed:
        findings = [f for f in findings if f.suppressed is None]
    findings.sort(key=lambda f: (f.location.file, f.location.line, f.id))
    return findings
