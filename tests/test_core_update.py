"""CM7c: a atualizacao do canal do site (core/update) e a ferramenta que assina os avisos (tools/release_update.py).

Um asmdbg.exe compilado com o canal (build/core-update-test, porta fixa) contra um site de mentira. O "instalador" e um
programa que so anota os argumentos: instalar de verdade mexeria no registro do usuario.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fake_license_server as fake  # noqa: E402
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, TOOLCHAIN, built_core  # noqa: E402, F401 - builds core/

sys.path.insert(0, str(REPO / "tools"))
import build_dist  # noqa: E402
import release_update  # noqa: E402

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(), reason="asmdbg toolchain not installed")

PORT = 8792
SITE = f"http://127.0.0.1:{PORT}"
CHANNEL = REPO / "build" / "core-update-test"
CURRENT = build_dist.product_versions()["core/CMakeLists.txt"]
MAJOR, MINOR, PATCH = (int(n) for n in CURRENT.split("."))
NEWER = f"{MAJOR}.{MINOR}.{PATCH + 1}"
HOUR = 3600


@pytest.fixture(scope="module")
def program(built_core):  # noqa: F811
    for args in (["--preset", "debug", "-B", str(CHANNEL), f"-DASMDBG_LICENSE_SERVER={SITE}",
                  f"-DASMDBG_LICENSE_PUBLIC_KEY={fake.TEST_PUBLIC_KEY}", f"-DASMDBG_UPDATE_PUBLIC_KEY={fake.TEST_PUBLIC_KEY}"],
                 ["--build", str(CHANNEL), "--target", "asmdbg"]):
        r = subprocess.run([str(CMAKE_BIN / "cmake.exe"), *args], cwd=REPO / "core", capture_output=True, text=True, errors="replace")
        assert r.returncode == 0, r.stdout + r.stderr
    return CHANNEL / "asmdbg.exe"


@pytest.fixture(scope="module")
def setup_exe(tmp_path_factory):
    """O instalador de mentira: escreve os argumentos e a pasta atual em ran.txt, ao lado dele."""
    folder = tmp_path_factory.mktemp("setup")
    (folder / "setup.c").write_text(
        '#include <stdio.h>\n#include <windows.h>\nint main(int n, char **a) { char d[999]; GetCurrentDirectoryA(999, d);\n'
        'FILE *f = fopen("ran.tmp", "w"); for (int i = 1; i < n; i++) fprintf(f, "%s\\n", a[i]); fprintf(f, "%s\\n", d);\n'
        'fclose(f); return rename("ran.tmp", "ran.txt"); }\n')
    gcc = next(TOOLCHAIN.glob("mingw-*")) / "bin" / "gcc.exe"
    env = dict(os.environ, PATH=str(gcc.parent) + os.pathsep + os.environ["PATH"])
    subprocess.run([str(gcc), "setup.c", "-o", "setup.exe"], cwd=folder, env=env, check=True)
    return (folder / "setup.exe").read_bytes()


class Site:
    def __init__(self):
        self.files: dict[str, bytes] = {}
        self.status = 200
        self.asked: list[tuple[str, str]] = []

    def publish(self, installer: bytes, private: int = fake.TEST_PRIVATE_KEY, **changes) -> None:
        self.files["/setup.exe"] = installer
        payload = {"product": "asmdbg", "kind": "update", "version": NEWER, "url": SITE + "/setup.exe",
                   "sha256": hashlib.sha256(installer).hexdigest(), "size": len(installer), "notes": "Correção na análise.", **changes}
        self.files[f"/updates/{MAJOR}.txt"] = (fake.make_token(payload, private) + "\r\n").encode()

    def asks(self) -> int:
        return sum(path.startswith("/updates/") for path, _ in self.asked)


@pytest.fixture
def site():
    s = Site()

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            s.asked.append((self.path, self.headers["User-Agent"]))
            data = s.files.get(self.path)
            self.send_response(s.status if data is not None else 404)
            self.send_header("Content-Length", str(len(data or b"")))
            self.end_headers()
            self.wfile.write(data or b"")

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    s.close = lambda: (server.shutdown(), server.server_close())
    yield s
    s.close()


class Program:
    def __init__(self, exe: Path, tmp_path: Path):
        self.exe, self.env = exe, dict(os.environ, LOCALAPPDATA=str(tmp_path / "local"))
        self.folder = tmp_path / "local" / "asmdbg" / "update"

    def raw(self, *args: str) -> subprocess.CompletedProcess:
        return subprocess.run([str(self.exe), "update", *args], env=self.env, capture_output=True, timeout=60)

    def __call__(self, *args: str) -> dict:
        r = self.raw(*args, "--json")
        answer = json.loads(r.stdout.decode("utf-8").splitlines()[-1])
        assert r.returncode == (0 if answer["ok"] else 1)
        return answer

    def back(self, seconds: int) -> None:
        """Como se tudo tivesse sido `seconds` antes."""
        path = self.folder / "update.json"
        state = json.loads(path.read_text(encoding="utf-8"))
        path.write_text(json.dumps(state | {"checked": state["checked"] - seconds, "last_try": state["last_try"] - seconds}), encoding="utf-8")

    def installers(self) -> list[str]:
        return sorted(p.name for p in self.folder.glob("asmdbg-setup-*"))


@pytest.fixture
def asmdbg(program, tmp_path):
    return Program(program, tmp_path)


def test_source_build_never_asks(built_core, tmp_path):  # noqa: F811
    plain = Program(BUILD / "asmdbg.exe", tmp_path)
    for command in ("status", "check", "download", "install"):
        assert plain(command)["status"] == {"channel": False}
    assert not plain.folder.exists()
    assert plain.raw("check", "x").returncode == 2 and plain.raw("status", "--daily").returncode == 2


def test_finds_downloads_and_installs(asmdbg, site, setup_exe, tmp_path):
    assert asmdbg("status")["status"] == {"channel": True, "current": CURRENT, "available": False, "version": "", "notes": "",
                                          "size": 0, "downloaded": False, "checked": 0, "problem": ""}
    assert not asmdbg("download")["ok"] and not asmdbg("install")["ok"]
    site.publish(setup_exe)
    status = asmdbg("check")["status"]
    assert status["available"] and status["version"] == NEWER and status["notes"] == "Correção na análise."
    assert status["size"] == len(setup_exe) and not status["downloaded"]
    assert site.asked == [(f"/updates/{MAJOR}.txt", f"asmdbg-update/{CURRENT}")]      # nada mais e enviado
    assert not asmdbg("install")["ok"]
    r = asmdbg.raw("download", "--json").stdout.decode("utf-8").splitlines()
    assert r[-2].startswith("baixando: 100%") and json.loads(r[-1])["status"]["downloaded"]
    assert asmdbg.installers() == [f"asmdbg-setup-{NEWER}.exe"]
    asked = len(site.asked)
    assert asmdbg("download")["ok"] and len(site.asked) == asked        # ja esta la, intacto

    answer = asmdbg("install")
    assert not answer["ok"] and "não é uma instalação" in answer["error"]
    installed = tmp_path / "Meus Programas" / "asmdbg"
    installed.mkdir(parents=True)
    (installed / "AsmdbgUI.exe").touch()
    asmdbg.exe = Path(shutil.copy(asmdbg.exe, installed))
    assert asmdbg("install")["ok"]
    ran = asmdbg.folder / "ran.txt"
    for _ in range(100):
        if ran.exists():
            break
        time.sleep(0.05)
    assert ran.read_text().splitlines() == ["/update", f"/D={installed}", str(asmdbg.folder)]


def test_asks_once_a_day_and_retries_after_an_hour(asmdbg, site, setup_exe):
    assert asmdbg("check", "--daily")["ok"] and site.asks() == 1        # 404: ainda nada publicado
    asmdbg("check", "--daily")
    assert site.asks() == 1
    asmdbg("check")
    assert site.asks() == 2
    asmdbg.back(25 * HOUR)
    site.publish(setup_exe)
    site.status = 503
    answer = asmdbg("check", "--daily")
    assert not answer["ok"] and "503" in answer["status"]["problem"] and site.asks() == 3
    assert asmdbg("check", "--daily")["ok"] and site.asks() == 3
    asmdbg.back(HOUR)
    site.status = 200
    assert asmdbg("check", "--daily")["status"]["available"] and site.asks() == 4
    assert asmdbg("status")["status"]["problem"] == ""
    asmdbg.back(-1000 * HOUR)       # o relogio esteve adiantado
    asmdbg("check", "--daily")
    assert site.asks() == 5


def test_offline_keeps_what_was_found(asmdbg, site, setup_exe):
    site.publish(setup_exe)
    asmdbg("check")
    site.close()
    answer = asmdbg("check")
    assert not answer["ok"] and "sem conexão" in answer["error"] and answer["status"]["version"] == NEWER
    assert not asmdbg("download")["ok"] and asmdbg.installers() == []


@pytest.mark.parametrize("version", [CURRENT, f"{MAJOR}.{max(MINOR - 1, 0)}.0"])
def test_same_or_older_version_is_not_an_update(asmdbg, site, setup_exe, version):
    site.publish(setup_exe, version=version)
    answer = asmdbg("check")
    assert answer["ok"] and not answer["status"]["available"]
    assert not asmdbg("download")["ok"]


def test_versions_are_compared_as_numbers(asmdbg, site, setup_exe):
    site.publish(setup_exe, version=f"{MAJOR}.{MINOR + 10}.0")
    assert asmdbg("check")["status"]["available"]


@pytest.mark.parametrize("changes", [{"private": 12345}, {"version": f"{MAJOR + 1}.0.0"}, {"version": NEWER + ".1"}, {"version": "..\\..\\x"},
                                     {"version": ""}, {"kind": "license"}, {"product": "x"}, {"sha256": "ab"}, {"sha256": "G" * 64},
                                     {"size": 0}, {"size": "1"}, {"url": ""}])
def test_refuses_notices_it_should_not_trust(asmdbg, site, setup_exe, changes):
    site.publish(setup_exe, **changes)
    answer = asmdbg("check")
    assert not answer["ok"] and not answer["status"]["available"] and answer["status"]["problem"]


def test_a_page_in_place_of_the_notice(asmdbg, site):
    for text in (b"", b"<html>portal</html>", b"a.b", b"[]", b"x" * 300_000):
        site.files[f"/updates/{MAJOR}.txt"] = text
        assert not asmdbg("check")["ok"]


def test_edited_state_is_worth_nothing(asmdbg, site, setup_exe):
    site.publish(setup_exe)
    asmdbg("check")
    path = asmdbg.folder / "update.json"
    state = json.loads(path.read_text(encoding="utf-8"))
    forged = {"product": "asmdbg", "kind": "update", "version": NEWER, "url": SITE + "/x", "sha256": "a" * 64, "size": 1}
    path.write_text(json.dumps(state | {"release": fake.make_token(forged, 12345)}))
    assert not asmdbg("status")["status"]["available"]
    path.write_text("[1")
    assert not asmdbg("status")["status"]["available"] and asmdbg("check")["status"]["available"]


def test_wrong_or_changed_installer_never_runs(asmdbg, site, setup_exe, tmp_path):
    site.publish(setup_exe)
    asmdbg("check")
    site.files["/setup.exe"] = setup_exe[:-1] + b"X"
    answer = asmdbg("download")
    assert not answer["ok"] and "não é o instalador assinado" in answer["error"] and asmdbg.installers() == []
    site.files["/setup.exe"] = setup_exe
    assert asmdbg("download")["ok"]
    (asmdbg.folder / f"asmdbg-setup-{NEWER}.exe").write_bytes(setup_exe[:-1] + b"X")
    (tmp_path / "AsmdbgUI.exe").touch()
    asmdbg.exe = Path(shutil.copy(asmdbg.exe, tmp_path))
    answer = asmdbg("install")
    assert not answer["ok"] and "mudou depois" in answer["error"]
    assert not (asmdbg.folder / "ran.txt").exists()
    assert asmdbg("download")["ok"] and asmdbg("install")["ok"]


def test_old_installers_are_deleted(asmdbg, site, setup_exe):
    site.publish(setup_exe)
    asmdbg("check")
    asmdbg("download")
    for name in (f"asmdbg-setup-{CURRENT}.exe", f"asmdbg-setup-{NEWER}.exe.1f.part"):
        (asmdbg.folder / name).touch()
    asmdbg("check", "--daily")
    assert asmdbg.installers() == [f"asmdbg-setup-{NEWER}.exe"]


def test_text_for_the_terminal(asmdbg, site, setup_exe):
    assert "Ainda não procurei" in asmdbg.raw("status").stdout.decode("utf-8")
    assert "é a versão mais nova" in asmdbg.raw("check").stdout.decode("utf-8")
    site.publish(setup_exe)
    out = asmdbg.raw("check").stdout.decode("utf-8")
    assert f"versão nova: {NEWER}" in out and "Correção na análise." in out


@pytest.mark.parametrize("args", [[f"-DASMDBG_UPDATE_PUBLIC_KEY={'a' * 128}"],
                                  [f"-DASMDBG_UPDATE_PUBLIC_KEY={'A' * 128}", "-DASMDBG_LICENSE_SERVER=https://x.com",
                                   f"-DASMDBG_LICENSE_PUBLIC_KEY={'a' * 128}"]])
def test_half_configured_channel_does_not_build(built_core, tmp_path, args):  # noqa: F811
    r = subprocess.run([str(CMAKE_BIN / "cmake.exe"), "--preset", "debug", "-B", str(tmp_path / "b"), *args], cwd=REPO / "core",
                       capture_output=True, text=True, errors="replace")
    assert r.returncode != 0 and "ASMDBG_UPDATE_PUBLIC_KEY" in r.stderr


# ------------------------------------------------------------------ a ferramenta que assina

def test_release_tool_signs_what_the_program_accepts(built_core, tmp_path, monkeypatch, site, setup_exe):  # noqa: F811
    key, password = tmp_path / "keys" / "update.pem", ["pass:senha de teste"]
    release_update.create_key(key, password)
    assert b"ENCRYPTED" in key.read_bytes()
    with pytest.raises(SystemExit):
        release_update.create_key(key, password)
    public = release_update.public_key(key, password)
    installer = tmp_path / "setup.exe"
    installer.write_bytes(setup_exe)
    monkeypatch.setattr(release_update, "file_version", lambda path: NEWER)
    monkeypatch.setattr(build_dist, "product_versions", lambda: {"x": NEWER})
    channel = {"server": SITE, "public_key": "ab", "update_public_key": public}
    monkeypatch.setattr(build_dist, "read_channel", lambda: channel)
    notes = tmp_path / "novidades.txt"
    notes.write_text("Várias correções.\n", encoding="utf-8")
    args = argparse.Namespace(installer=installer, url="https://x.com/setup.exe", notes=notes, out=tmp_path / "out", key=key, password=password)
    for _ in range(8):      # r e s com e sem zeros a esquerda
        path = release_update.publish(args)
        assert path.name == f"{MAJOR}.txt"
        body, signature = path.read_text().split(".")
        assert len(signature) == 86
    # o asmdbg.exe com esta chave aceita
    build = tmp_path / "b"
    for command in (["--preset", "debug", "-B", str(build), f"-DASMDBG_LICENSE_SERVER={SITE}", f"-DASMDBG_LICENSE_PUBLIC_KEY={fake.TEST_PUBLIC_KEY}",
                     f"-DASMDBG_UPDATE_PUBLIC_KEY={public}"], ["--build", str(build), "--target", "asmdbg"]):
        assert subprocess.run([str(CMAKE_BIN / "cmake.exe"), *command], cwd=REPO / "core", capture_output=True).returncode == 0
    site.files[f"/updates/{MAJOR}.txt"] = path.read_bytes()
    status = Program(build / "asmdbg.exe", tmp_path)("check")["status"]
    assert status["version"] == NEWER and status["notes"] == "Várias correções."

    channel["update_public_key"] = "0" * 128
    with pytest.raises(SystemExit, match="recusaria"):
        release_update.publish(args)
    channel["update_public_key"] = ""
    with pytest.raises(SystemExit, match="update_public_key"):
        release_update.publish(args)
    monkeypatch.setattr(build_dist, "product_versions", lambda: {"x": NEWER, "y": CURRENT})
    with pytest.raises(SystemExit, match="versoes diferentes"):
        release_update.publish(args)


def test_versions_that_differ_stop_only_the_installer_that_updates_itself(monkeypatch, capsys):
    monkeypatch.setattr(build_dist, "product_versions", lambda: {"a": "1.0.0", "b": "0.8.0"})
    build_dist.check_versions(False)
    assert "AVISO" in capsys.readouterr().out
    with pytest.raises(SystemExit, match="versoes diferentes"):
        build_dist.check_versions(True)


def test_version_written_in_the_executable():
    assert release_update.file_version(CMAKE_BIN / "cmake.exe") == "4.5.1"
