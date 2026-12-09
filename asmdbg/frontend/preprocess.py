"""nasm -E com as flags da unidade + mapeamento de volta ao fonte original.

O NASM escreve marcadores no texto pre-processado:

    %line N+M arquivo

= a proxima linha veio da linha N de 'arquivo', e cada linha seguinte avanca M (M=0:
expansao de macro embutida, todas as linhas pertencem a mesma linha do fonte). Linhas de
diretiva e de ramos %if falsos somem; o NASM emite um novo %line ao retomar.

Particularidade do NASM 3: a expansao de uma macro multilinha definida com %macro e
marcada com a linha da DEFINICAO (ex.: SDL_FRECT em SDL_structs.inc:9), nao da chamada.
Para reportar achados no lugar certo, cada linha guarda:
  pos  = de onde o texto veio (o que o %line diz);
  site = onde reportar (para corpo de %macro: a linha da chamada).
"""

from __future__ import annotations

import re
import subprocess
from collections.abc import Mapping
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.frontend.directives import DirectiveScan, SrcPos, scan_directives
from asmdbg.frontend.units import NasmUnit

LINE_MARKER = re.compile(r"^%line\s+(\d+)(?:\+(\d+))?(?:\s+(.*?))?\s*$")


class PreprocessError(Exception):
    def __init__(self, unit: NasmUnit, stderr: str):
        super().__init__(f"nasm -E falhou em {unit.source}:\n{stderr.strip()}")
        self.unit = unit
        self.stderr = stderr


@dataclass(frozen=True)
class PPLine:
    text: str
    pos: SrcPos  # origem do texto segundo o %line
    site: SrcPos  # onde reportar achados desta linha
    expansion: bool  # veio de expansao de macro (passo 0 ou corpo de %macro)


@dataclass
class Conflict:
    """Ramo %if cuja avaliacao propria discorda do que o nasm -E emitiu."""

    file: Path
    line: int
    predicted: bool | None
    observed: bool


@dataclass
class Preprocessed:
    unit: NasmUnit
    lines: list[PPLine]
    scan: DirectiveScan
    stderr: str = ""
    conflicts: list[Conflict] = field(default_factory=list)

    def code_lines(self) -> list[PPLine]:
        return [ln for ln in self.lines if ln.text.strip()]

    def emitted_sites(self) -> set[tuple[Path, int]]:
        return {(ln.site.file, ln.site.line) for ln in self.code_lines()}


def _resolve(name: str, cwd: Path) -> Path:
    name = name.strip()
    if len(name) >= 2 and name[0] == name[-1] and name[0] in "\"'":
        name = name[1:-1]
    p = Path(name)
    if not p.is_absolute():
        p = cwd / p
    return p.resolve()


def parse_line_markers(
    text: str,
    source: Path,
    cwd: Path,
    macro_bodies: Mapping[tuple[Path, int], int] | set[tuple[Path, int]] | None = None,
    invocations: set[tuple[Path, int]] | None = None,
) -> list[PPLine]:
    """Converte a saida do nasm -E em linhas com origem (pos) e local de relatorio (site).

    Para expansoes de %macro, site = primeira chamada de macro conhecida (invocations) a
    partir da ancora = ultima posicao vista fora de corpo de macro (linha emitida ou
    %line de retomada). Sem chamada conhecida, site = ancora.

    Chamadas seguidas sem linha emitida entre elas: o NASM abre cada expansao com um
    %line para o corpo; um %line que volta (ou repete) uma linha do corpo da mesma macro
    ja pendente marca o inicio de uma nova expansao.
    """
    if macro_bodies is None:
        body: Mapping[tuple[Path, int], int] = {}
    elif isinstance(macro_bodies, Mapping):
        body = macro_bodies
    else:
        body = {k: 0 for k in macro_bodies}
    calls: dict[Path, list[int]] = {}
    for f, n in invocations or ():
        calls.setdefault(f, []).append(n)
    for v in calls.values():
        v.sort()
    out: list[PPLine] = []
    cur_file, cur_line, step = Path(source).resolve(), 1, 1
    pending: list[int] = []  # indices de linhas de corpo de macro esperando a linha da chamada
    last_body: tuple[int, Path, int] | None = None  # (macro, arquivo, linha) da ultima linha pendente
    anchor: SrcPos | None = None
    cache: dict[str, Path] = {}

    def flush(resume: SrcPos | None) -> SrcPos | None:
        nonlocal anchor, last_body
        last_body = None
        if not pending:
            return None
        site = anchor or resume or out[pending[0]].pos
        if anchor is not None:
            for n in calls.get(anchor.file, ()):
                if n >= anchor.line and (resume is None or resume.file != anchor.file or n < resume.line):
                    site = SrcPos(anchor.file, n)
                    break
        for i in pending:
            ln = out[i]
            out[i] = PPLine(ln.text, ln.pos, site, True)
        pending.clear()
        anchor = site
        return site

    for raw in text.splitlines():
        m = LINE_MARKER.match(raw)
        if m:
            cur_line = int(m.group(1))
            step = int(m.group(2)) if m.group(2) is not None else 1
            if m.group(3):
                key = m.group(3)
                if key not in cache:
                    cache[key] = _resolve(key, cwd)
                cur_file = cache[key]
            macro = body.get((cur_file, cur_line))
            if macro is None:
                flush(SrcPos(cur_file, cur_line))
                anchor = SrcPos(cur_file, cur_line)
            elif last_body is not None and last_body[0] == macro and last_body[1] == cur_file and cur_line <= last_body[2]:
                site = flush(None)  # nova expansao da mesma macro: a proxima chamada vem depois
                if site is not None:
                    anchor = SrcPos(site.file, site.line + 1)
            continue
        pos = SrcPos(cur_file, cur_line)
        macro = body.get((cur_file, cur_line))
        if macro is not None:
            out.append(PPLine(raw, pos, pos, True))
            pending.append(len(out) - 1)
            last_body = (macro, cur_file, cur_line)
        else:
            flush(pos)
            out.append(PPLine(raw, pos, pos, step == 0))
            anchor = pos
        cur_line += step
    flush(None)
    return out


def run_nasm_e(unit: NasmUnit) -> tuple[str, str]:
    from asmdbg.frontend import overlay

    with overlay.materialized(unit.source) as (src, extra, fix):
        cmd = [unit.nasm, "-E", *unit.nasm_args(), *extra, src]
        r = subprocess.run(cmd, cwd=unit.cwd, capture_output=True)
        stdout = fix(r.stdout.decode("utf-8", errors="replace"))
        stderr = fix(r.stderr.decode("utf-8", errors="replace"))
    if r.returncode != 0:
        raise PreprocessError(unit, stderr)
    return stdout, stderr


def reconcile(pp: Preprocessed) -> None:
    """Confere a avaliacao propria dos %if com o que o NASM emitiu e preenche os desconhecidos."""
    emitted = pp.emitted_sites()
    scan = pp.scan
    # O mesmo arquivo incluido mais de uma vez gera um ramo por inclusao com a mesma (arquivo,
    # linha): a saida do NASM so diz se ALGUMA inclusao emitiu. Ex.: guarda %ifndef X, ativa na
    # 1a inclusao e inativa na 2a.
    active_sibling: dict[tuple, bool] = {}
    for b in scan.branches:
        if b.active:
            active_sibling[(b.file, b.start)] = True
    for b in scan.branches:
        if not b.content:
            continue
        observed = any((b.file, n) in emitted for n in b.content)
        if b.active is None:
            b.active = observed
        elif b.active != observed:
            if b.active is False and observed and active_sibling.get((b.file, b.start)):
                continue  # o que foi emitido veio da outra inclusao, ativa
            pp.conflicts.append(Conflict(b.file, b.start, b.active, observed))
            b.active = observed
    for d in scan.directives:
        if d.active is None and d.branch >= 0:
            d.active = scan.branches[d.branch].active


def preprocess(unit: NasmUnit) -> Preprocessed:
    scan = scan_directives(unit)
    text, stderr = run_nasm_e(unit)
    lines = parse_line_markers(text, unit.source, unit.cwd, scan.macro_body_map(), scan.invocations)
    pp = Preprocessed(unit, lines, scan, stderr)
    reconcile(pp)
    return pp
