"""Servidor de licencas de mentira: o contrato de docs/licenca/API.md, em memoria, para os testes e para
experimentar as telas. NAO e o servidor de producao: a chave privada abaixo e publica.

Uso manual:  python tests/fake_license_server.py [PORTA]     (padrao 8791)
Chaves aceitas: TEST-0001 (duas maquinas), TEST-CHEIA (sem vaga), TEST-CANCELADA.
"""

from __future__ import annotations

import base64
import hashlib
import json
import secrets
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# ECDSA P-256 em Python puro (o .venv so tem o pytest); serve para testar, nao para producao.
P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
     0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)


def _add(a, b):
    if a is None:
        return b
    if b is None:
        return a
    if a[0] == b[0]:
        if (a[1] + b[1]) % P == 0:
            return None
        slope = (3 * a[0] * a[0] - 3) * pow(2 * a[1], -1, P) % P
    else:
        slope = (b[1] - a[1]) * pow(b[0] - a[0], -1, P) % P
    x = (slope * slope - a[0] - b[0]) % P
    return x, (slope * (a[0] - x) - a[1]) % P


def _multiply(k, point):
    result = None
    while k:
        if k & 1:
            result = _add(result, point)
        point = _add(point, point)
        k >>= 1
    return result


def public_key_hex(private: int) -> str:
    x, y = _multiply(private, G)
    return f"{x:064x}{y:064x}"


def sign(private: int, message: bytes) -> bytes:
    digest = int.from_bytes(hashlib.sha256(message).digest(), "big")
    while True:
        k = secrets.randbelow(N - 1) + 1
        r = _multiply(k, G)[0] % N
        s = pow(k, -1, N) * (digest + r * private) % N
        if r and s:
            return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def _b64(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


TEST_PRIVATE_KEY = int.from_bytes(hashlib.sha256(b"asmdbg test key, never for production").digest(), "big") % N
TEST_PUBLIC_KEY = public_key_hex(TEST_PRIVATE_KEY)
DAY = 86400


def make_token(payload: dict, private: int = TEST_PRIVATE_KEY) -> str:
    body = _b64(json.dumps(payload).encode())
    return f"{body}.{_b64(sign(private, body.encode()))}"


class Denied(Exception):
    pass


class LicenseService:
    """As regras do servidor. `now` pode ser trocado pelos testes; None = o relogio do computador."""

    def __init__(self):
        self.now: int | None = None
        self.keys = {
            "TEST-0001": {"major": 0, "limit": 2, "machines": set(), "revoked": False, "permanent": False},
            "TEST-CHEIA": {"major": 0, "limit": 0, "machines": set(), "revoked": False, "permanent": False},
            "TEST-CANCELADA": {"major": 0, "limit": 2, "machines": set(), "revoked": True, "permanent": False},
        }
        self.trials: dict[str, int] = {}
        self.requests: list[tuple[str, dict]] = []
        self.break_with = None      # funcao (caminho, resposta) -> (status, texto): servidor com defeito

    def clock(self) -> int:
        return int(time.time()) if self.now is None else self.now

    def license_payload(self, name: str, machine: str, nonce: str = "") -> dict:
        key = self.keys[name]
        now = self.clock()
        return {"product": "asmdbg", "kind": "license", "key": name, "machine": machine, "nonce": nonce,
                "major": key["major"], "issued": now, "check_by": None if key["permanent"] else now + 30 * DAY}

    def answer(self, what: str, q: dict) -> dict:
        self.requests.append((what, q))
        now, machine = self.clock(), q["machine"]
        if what == "trial":
            start = self.trials.setdefault(machine, now)
            return {"license": make_token({"product": "asmdbg", "kind": "trial", "machine": machine, "nonce": q["nonce"],
                                           "issued": now, "expires": start + 7 * DAY})}
        key = self.keys.get(q["key"])
        if key is None:
            raise Denied("unknown_key")
        if key["revoked"]:
            raise Denied("revoked")
        if what == "deactivate":
            if machine not in key["machines"]:
                raise Denied("machine_released")
            key["machines"].discard(machine)
            return {}
        if what == "renew" and machine not in key["machines"]:
            raise Denied("machine_released")
        if machine not in key["machines"] and len(key["machines"]) >= key["limit"]:
            raise Denied("machine_limit")
        key["machines"].add(machine)
        return {"license": make_token(self.license_payload(q["key"], machine, q["nonce"]))}


def start(service: LicenseService, port: int = 0) -> ThreadingHTTPServer:
    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            try:
                status, answer = 200, service.answer(self.path.removeprefix("/v1/"), body)
            except Denied as e:
                status, answer = 403, {"error": str(e)}
            text = json.dumps(answer)
            if service.break_with is not None:
                status, text = service.break_with(self.path, text)
            data = text.encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


if __name__ == "__main__":
    chosen = int(sys.argv[1]) if len(sys.argv) > 1 else 8791
    start(LicenseService(), chosen)
    print(f"http://127.0.0.1:{chosen}  chave publica: {TEST_PUBLIC_KEY}", flush=True)
    threading.Event().wait()
