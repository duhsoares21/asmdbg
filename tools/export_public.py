"""Monta a copia publica do asmdbg (sem nada pessoal) a partir do HEAD deste repositorio.

Uso: python tools/export_public.py DESTINO

Fica de fora: rascunhos, transcricoes, o diario de desenvolvimento, a configuracao e a copia
congelada do projeto de jogo usado como referencia, e este proprio script. Nos demais arquivos o
nome desse projeto e caminhos da maquina de desenvolvimento viram textos genericos. Os testes que
dependem da copia congelada pulam sozinhos quando ela nao existe.
Este script nao vai para o repositorio publico.
"""

from __future__ import annotations

import io
import subprocess
import sys
import tarfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]

EXCLUDE_FILES = {
    "transcript.html", "teste.txt", "norel.asm", "norel.nopie", "norel.o", "asmdbg.toml",
    "docs/CONTINUIDADE.md", "tools/export_public.py",
}
EXCLUDE_DIRS = ("tests/fixtures/bricksmash_c524549/", "docs/design/")  # mockups mostram o projeto de referencia

# Trocas especificas antes das genericas.
SPECIFIC = {
    "examples/crashdemo/main.c": [
        ("(mesma classe do crash antigo do\n * Brick Smash).", "(a classe de crash que motivou o asmdbg)."),
    ],
    "tests/test_frontend.py": [
        ('os.environ.get("ASMDBG_BRICKSMASH_LIVE", "C:/Users/edusc/Documents/ASM/Brick Smash")',
         'os.environ.get("ASMDBG_REFGAME_LIVE", "<ausente>")'),
    ],
    "tests/corpus_lib.py": [("docs/CONTINUIDADE.md, secao Corpus", "docs/REGRAS.md")],
    "asmdbg/cprotos/cparse.py": [(" (ver CONTINUIDADE)", "")],
    "ui/AsmdbgUI/Theme.cs": [(" (docs/design/asmdbg Synthwave Layouts v2.html)", "")],
    "docs/GUIA.md": [
        ("O `asmdbg.toml` deste repositório é o do Brick Smash (`--root` aponta para a pasta dele).\n", ""),
    ],
}
GENERIC = [
    ("Copyright (c) 2026 Eduardo", "Copyright (c) 2026 asmdbg "),  # mesma largura na moldura
    ("C:\\Users\\edusc\\", "C:\\Users\\dev\\"),
    ("C:/Users/edusc/", "C:/Users/dev/"),
    ("Brick Smash", "projeto de referência"),
    ("BrickSmash", "RefGame"),
    ("BRICKSMASH", "REFGAME"),
    ("BRICK_SMASH", "REF_GAME"),
    ("bricksmash", "refgame"),
]
FORBIDDEN = ("edusc", "eduardo", "dudu1234", "brick smash", "bricksmash", "devmedia")


def main() -> None:
    dest = Path(sys.argv[1]).resolve()
    if dest.exists() and any(p.name != ".git" for p in dest.iterdir()):
        raise SystemExit(f"{dest} nao esta vazio")
    dest.mkdir(parents=True, exist_ok=True)
    tar = subprocess.run(["git", "archive", "--format=tar", "HEAD"], cwd=REPO, capture_output=True, check=True).stdout
    problems = []
    with tarfile.open(fileobj=io.BytesIO(tar)) as tf:
        for m in tf.getmembers():
            if not m.isfile() or m.name in EXCLUDE_FILES or m.name.startswith(EXCLUDE_DIRS):
                continue
            data = tf.extractfile(m).read()
            name = "docs/GUIA.md" if m.name == "docs/GUIA.md" else m.name
            try:
                text = data.decode("utf-8")
            except UnicodeDecodeError:
                text = None
            if text is not None:
                crlf = "\r\n" in text
                text = text.replace("\r\n", "\n")
                for old, new in SPECIFIC.get(name, []):
                    if old not in text:
                        raise SystemExit(f"{name}: troca especifica nao encontrada: {old[:50]!r}")
                    text = text.replace(old, new)
                for old, new in GENERIC:
                    text = text.replace(old, new)
                low = text.lower()
                problems += [f"{name}: {w}" for w in FORBIDDEN if w in low]
                if crlf:
                    text = text.replace("\n", "\r\n")
                data = text.encode("utf-8")
            else:
                low = data.lower()
                problems += [f"{name}: {w}" for w in FORBIDDEN if w.encode() in low]
            out = dest / name
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(data)
            if m.mode & 0o111:
                out.chmod(0o755)
    if problems:
        raise SystemExit("ainda ha dados pessoais:\n  " + "\n  ".join(problems))
    print(f"copia publica em {dest}")


if __name__ == "__main__":
    main()
