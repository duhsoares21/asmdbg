"""E6: texto ainda nao salvo do editor por cima do arquivo do disco (analise ao digitar).

Dentro de ``use({caminho: texto})`` a leitura das fontes (varredura de diretivas, higiene) usa o texto
do editor e o NASM (``nasm -E`` e a montagem do BLD001) recebe uma copia temporaria com o mesmo nome,
com a pasta do original no -I; os caminhos da copia na saida voltam a ser os do original.
"""

from __future__ import annotations

import contextlib
import os
import shutil
import tempfile
from pathlib import Path

_TEXTS: dict[str, str] = {}


def _key(p) -> str:
    return os.path.normcase(str(Path(p).resolve()))


@contextlib.contextmanager
def use(texts: dict):
    global _TEXTS
    old = _TEXTS
    _TEXTS = {**old, **{_key(p): t for p, t in texts.items()}}
    try:
        yield
    finally:
        _TEXTS = old


def text_of(path) -> str | None:
    return _TEXTS.get(_key(path)) if _TEXTS else None


def read_text(path) -> str:
    t = text_of(path)
    return t if t is not None else Path(path).read_text(encoding="utf-8", errors="replace")


@contextlib.contextmanager
def materialized(source):
    """(caminho para o NASM, args extras, funcao que troca a copia pelo original no texto)."""
    t = text_of(source)
    if t is None:
        yield str(source), [], (lambda s: s)
        return
    tmp = Path(tempfile.mkdtemp(prefix="asmdbg-live-"))
    try:
        copy = tmp / Path(source).name
        copy.write_text(t, encoding="utf-8", newline="")
        orig = str(Path(source))
        reps = [(str(copy), orig), (copy.as_posix(), Path(source).as_posix())]

        def fix(s: str) -> str:
            for a, b in reps:
                s = s.replace(a, b)
            return s

        yield str(copy), ["-I" + str(Path(source).parent) + os.sep], fix
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
