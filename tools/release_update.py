"""Publica uma versao nova para o asmdbg do site se atualizar (CM7c, docs/licenca/ATUALIZACAO.md).

  python tools/release_update.py key                          cria a chave das atualizacoes, uma vez so, e mostra a publica
  python tools/release_update.py sign INSTALADOR --url URL [--notes ARQUIVO] [--out PASTA]
                                                              assina o aviso da versao: PASTA/MAJOR.txt, para o site

A chave privada fica em %USERPROFILE%\\.asmdbg-keys\\update-key.pem, cifrada com a senha que voce escolher, e nunca vai para
um repositorio nem para um servidor. Quem tiver a chave e a senha pode instalar o que quiser em todos os computadores com o
asmdbg; sem ela, quem ja instalou nao recebe mais atualizacao nenhuma. Guarde uma copia fora deste computador.

Precisa do openssl (vem com o Git para Windows), que pede a senha.
"""

from __future__ import annotations

import argparse
import base64
import ctypes
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_dist  # noqa: E402

KEY = Path.home() / ".asmdbg-keys" / "update-key.pem"
ANSWER_LIMIT = 200 * 1024       # o asmdbg recusa respostas com mais de 256 KB


def openssl(*args: str, stdin: bytes | None = None) -> bytes:
    """O openssl conversa com o console para pedir a senha: so a saida e capturada."""
    git = shutil.which("git")
    beside_git = [p / "usr" / "bin" / "openssl.exe" for p in Path(git).resolve().parents] if git else []
    program = shutil.which("openssl") or next((str(p) for p in beside_git if p.is_file()), None)
    if program is None:
        raise SystemExit("falta o openssl (vem com o Git para Windows)")
    r = subprocess.run([program, *args], input=stdin, stdout=subprocess.PIPE)
    if r.returncode != 0:
        raise SystemExit("o openssl falhou")
    return r.stdout


def create_key(path: Path, password: list[str]) -> None:
    if path.exists():
        raise SystemExit(f"{path} ja existe: trocar a chave deixa quem ja instalou sem atualizacoes")
    path.parent.mkdir(parents=True, exist_ok=True)
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256", "-aes-256-cbc", "-out", str(path),
            *(["-pass", *password] if password else []))


def public_key(path: Path, password: list[str]) -> str:
    """X e Y em 128 digitos hex: o fim da chave publica em DER."""
    der = openssl("pkey", "-in", str(path), "-pubout", "-outform", "DER", *(["-passin", *password] if password else []))
    assert len(der) == 91 and der[26] == 4, "nao e uma chave P-256"
    return der[27:].hex()


def raw_signature(der: bytes) -> bytes:
    """r e s, 32 bytes cada, a partir do SEQUENCE { INTEGER r, INTEGER s } do openssl."""
    numbers, at = [], 2
    for _ in range(2):
        length = der[at + 1]
        numbers.append(int.from_bytes(der[at + 2:at + 2 + length], "big"))
        at += 2 + length
    return b"".join(n.to_bytes(32, "big") for n in numbers)


def base64url(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


def file_version(path: Path) -> str:
    """A versao gravada no .exe (N.N.N)."""
    api = ctypes.WinDLL("version")
    size = api.GetFileVersionInfoSizeW(str(path), None)
    data = ctypes.create_string_buffer(size or 1)
    value, length = ctypes.c_void_p(), ctypes.c_uint()
    if not size or not api.GetFileVersionInfoW(str(path), 0, size, data) \
            or not api.VerQueryValueW(data, "\\", ctypes.byref(value), ctypes.byref(length)):
        raise SystemExit(f"{path}: sem versao; nao parece o instalador")
    info = ctypes.cast(value, ctypes.POINTER(ctypes.c_uint32))
    return f"{info[2] >> 16}.{info[2] & 0xFFFF}.{info[3] >> 16}"


def notice(installer: Path, version: str, url: str, notes: str) -> dict:
    if not re.fullmatch(r"https://[^\s]+", url):
        raise SystemExit("o endereco do instalador tem de ser https://")
    with installer.open("rb") as f:
        sha256 = hashlib.file_digest(f, "sha256").hexdigest()
    return {"product": "asmdbg", "kind": "update", "version": version, "url": url, "sha256": sha256,
            "size": installer.stat().st_size, "issued": int(time.time()), "notes": notes}


def sign(payload: dict, key: Path, password: list[str]) -> str:
    body = base64url(json.dumps(payload, ensure_ascii=False).encode("utf-8"))
    der = openssl("dgst", "-sha256", "-sign", str(key), *(["-passin", *password] if password else []), stdin=body.encode())
    text = f"{body}.{base64url(raw_signature(der))}"
    if len(text) > ANSWER_LIMIT:
        raise SystemExit("as novidades sao longas demais")
    return text


def publish(args: argparse.Namespace) -> Path:
    version = file_version(args.installer)
    versions = build_dist.product_versions()
    if set(versions.values()) != {version}:
        raise SystemExit(f"o instalador diz {version} e o repositorio, {versions}. Com versoes diferentes o asmdbg instalaria a\n"
                         "mesma atualizacao para sempre: acerte as versoes e monte o instalador de novo")
    channel = build_dist.read_channel()
    if not channel["update_public_key"]:
        raise SystemExit("falta update_public_key em tools/license_channel.json: este instalador nao se atualizaria mais")
    if public_key(args.key, args.password) != channel["update_public_key"]:
        raise SystemExit("a chave nao e a de tools/license_channel.json: o asmdbg recusaria este aviso")
    notes = args.notes.read_text(encoding="utf-8").strip() if args.notes else ""
    text = sign(notice(args.installer, version, args.url, notes), args.key, args.password)
    args.out.mkdir(parents=True, exist_ok=True)
    path = args.out / f"{version.split('.')[0]}.txt"
    path.write_text(text, encoding="ascii")
    print(f"aviso da {version}: {path}\nPonha o instalador em {args.url} e so depois este arquivo em {channel['server']}/updates/{path.name}")
    return path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--key", type=Path, default=KEY)
    ap.add_argument("--password", nargs=1, default=[], help="no formato do openssl (pass:..., env:...); sem isto, ele pergunta")
    commands = ap.add_subparsers(dest="command", required=True)
    commands.add_parser("key")
    signing = commands.add_parser("sign")
    signing.add_argument("installer", type=Path)
    signing.add_argument("--url", required=True)
    signing.add_argument("--notes", type=Path)
    signing.add_argument("--out", type=Path, default=build_dist.REPO / "dist" / "updates")
    args = ap.parse_args()
    if args.command == "key":
        if not args.key.exists():
            create_key(args.key, args.password)
            print(f"chave criada em {args.key}: guarde uma copia dela e da senha fora deste computador")
        print('"update_public_key": "' + public_key(args.key, args.password) + '"')
    else:
        publish(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
