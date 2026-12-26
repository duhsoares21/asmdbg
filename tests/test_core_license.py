"""CM7b1: a licenca do canal do site (core/license), contra o servidor de mentira.

A maior parte roda o `license_tool`, que recebe a data: assim passam-se meses num teste. O fim usa um
asmdbg.exe compilado com licenca (build/core-license-test, porta fixa), para conferir o que o programa
de verdade bloqueia. A pasta de dados e sempre a do teste.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fake_license_server as fake  # noqa: E402
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: E402, F401 - builds core/

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(), reason="asmdbg toolchain not installed")

DAY = fake.DAY
START = 1_800_000_000
PORT = 8791
OFFLINE = "http://127.0.0.1:9"      # ninguem escuta: conexao recusada na hora


class Client:
    def __init__(self, folder: Path, url: str):
        self.folder, self.url, self.major, self.now = folder, url, 0, START

    def raw(self, *command: str) -> str:
        argv = [str(BUILD / "tests" / "license_tool.exe"), self.url, fake.TEST_PUBLIC_KEY, str(self.folder), str(self.major),
                str(self.now), *command]
        r = subprocess.run(argv, capture_output=True, timeout=60)
        assert r.returncode == 0, r.stderr
        return r.stdout.decode("utf-8")

    def __call__(self, *command: str) -> dict:
        return json.loads(self.raw(*command))

    def state(self) -> str:
        return self("status")["status"]["state"]

    def store(self) -> dict:
        return json.loads((self.folder / "license.json").read_text(encoding="utf-8"))


@pytest.fixture
def service():
    s = fake.LicenseService()
    s.now = START
    server = fake.start(s)
    s.url = f"http://127.0.0.1:{server.server_address[1]}"
    yield s
    server.shutdown()
    server.server_close()


@pytest.fixture
def client(built_core, service, tmp_path):  # noqa: F811
    return Client(tmp_path / "license", service.url)


def pass_time(client, service, days: float):
    client.now += int(days * DAY)
    service.now = client.now


def test_trial_starts_alone_and_ends_after_seven_days(client, service):
    r = client("tick")
    assert r["ok"] and r["status"]["state"] == "trial" and r["status"]["allowed"]
    assert "faltam 7 dias" in r["status"]["message"]
    pass_time(client, service, 6.5)
    assert "falta 1 dia " in client("status")["status"]["message"]
    pass_time(client, service, 0.5)
    r = client("status")["status"]
    assert r["state"] == "trial_ended" and not r["allowed"] and not r["editing"]
    # apagar o arquivo nao da outra avaliacao: o servidor lembra do computador
    (client.folder / "license.json").unlink()
    assert client("tick")["status"]["state"] == "trial_ended"


def test_first_opening_offline_works_for_three_days(client, service):
    client.url = OFFLINE
    r = client("tick")
    assert not r["ok"] and "sem conex" in r["error"]
    assert r["status"]["state"] == "not_checked" and r["status"]["allowed"] and r["status"]["problem"]
    pass_time(client, service, 2.9)
    assert client.state() == "not_checked"
    pass_time(client, service, 0.2)
    r = client("tick")["status"]
    assert r["state"] == "first_check_needed" and not r["allowed"] and not r["editing"]
    client.url = service.url
    client.now += 61        # bloqueado, tenta de novo a cada minuto
    r = client("tick")
    assert r["status"]["state"] == "trial" and r["status"]["problem"] == ""


def test_purchase_never_expires_only_the_confirmation_is_due(client, service):
    r = client("activate", " test-0001 ")
    assert r["ok"] and r["status"]["state"] == "active"
    assert r["status"]["key"] == "…0001" and "vitalícia" in r["status"]["message"]
    # com conexao, renova uma vez por dia, sozinho
    asked = len(service.requests)
    client("tick")
    assert len(service.requests) == asked
    for _ in range(100):
        pass_time(client, service, 1)
        client("tick")
    assert [q[0] for q in service.requests[asked:]] == ["renew"] * 100
    assert client.state() == "active"
    # um mes sem conexao: pede para confirmar, sem dizer que venceu
    client.url = OFFLINE
    pass_time(client, service, 29.9)
    assert client.state() == "active"
    pass_time(client, service, 0.2)
    r = client("tick")["status"]
    assert r["state"] == "check_needed" and not r["allowed"] and r["editing"]
    assert "vitalícia" in r["message"] and "venc" not in r["message"] and "expir" not in r["message"]
    # anos depois, basta a conexao voltar
    pass_time(client, service, 2000)
    client.url = service.url
    assert client("tick")["status"]["state"] == "active"


def test_permanent_file_never_asks_again(client, service, tmp_path):
    machine = client.raw("machine").strip()
    service.keys["TEST-0001"]["permanent"] = True
    for owner in (machine, "*"):
        path = tmp_path / "asmdbg.license"
        path.write_text(fake.make_token(service.license_payload("TEST-0001", owner)) + "\r\n")
        r = client("import", str(path))
        assert r["ok"] and r["status"]["state"] == "active" and r["status"]["until"] == 0
        asked = len(service.requests)
        pass_time(client, service, 5000)
        assert client("tick")["status"]["state"] == "active"
        assert client("refresh")["ok"] and len(service.requests) == asked
    path.write_text(fake.make_token(service.license_payload("TEST-0001", "f" * 64)))
    assert "outro computador" in client("import", str(path))["error"]


def test_server_can_answer_permanent_to_everyone(client, service):
    client("activate", "TEST-0001")
    service.keys["TEST-0001"]["permanent"] = True
    pass_time(client, service, 1)
    client("tick")
    client.url = OFFLINE
    pass_time(client, service, 5000)
    assert client.state() == "active"


def test_two_machines_and_giving_up_a_place(client, service):
    key = service.keys["TEST-0001"]
    key["machines"] = {"a" * 64, "b" * 64}
    client("tick")
    r = client("activate", "TEST-0001")
    assert not r["ok"] and "número máximo" in r["error"] and r["status"]["state"] == "trial"
    key["machines"].pop()
    assert client("activate", "TEST-0001")["status"]["state"] == "active"
    r = client("deactivate")
    assert r["ok"] and len(key["machines"]) == 1
    assert client("tick")["status"]["state"] == "trial"
    # sem conexao a vaga nao pode ser liberada, e a licenca continua
    client("activate", "TEST-0001")
    client.url = OFFLINE
    r = client("deactivate")
    assert not r["ok"] and r["status"]["state"] == "active"


def test_key_typed_offline_is_activated_later(client, service):
    client.url = OFFLINE
    r = client("activate", "TEST-0001")
    assert not r["ok"] and "foi guardada" in r["error"] and r["status"]["waiting"]
    client.url = service.url
    client.now += 3601
    r = client("tick")
    assert r["status"]["state"] == "active" and not r["status"]["waiting"]


def test_refused_key_does_not_stop_the_trial(client, service):
    r = client("activate", "ERRADA")
    assert not r["ok"] and "não encontrada" in r["error"] and r["status"]["state"] == "trial"


@pytest.mark.parametrize("reason", ["revoked", "released"])
def test_license_cancelled_on_the_server(client, service, reason):
    client("activate", "TEST-0001")
    key = service.keys["TEST-0001"]
    if reason == "revoked":
        key["revoked"] = True
    else:
        key["machines"].clear()
    pass_time(client, service, 1)
    r = client("tick")["status"]
    assert r["state"] == "refused" and not r["allowed"]
    key["revoked"] = False
    assert client("refresh")["status"]["state"] == "active"


def test_other_major_version(client, service):
    client("activate", "TEST-0001")
    client.major = 1
    r = client("status")["status"]
    assert r["state"] == "other_major" and not r["allowed"] and "0.x, que continua funcionando" in r["message"]
    client.major = 0
    assert client.state() == "active"
    client.major = 1
    service.keys["TEST-0001"]["major"] = 1      # comprou o upgrade
    assert client("refresh")["status"]["state"] == "active"
    client.major = 0
    assert client.state() == "active"


def test_clock_set_back_or_wrong(client, service):
    client("tick")
    pass_time(client, service, 8)
    assert client.state() == "trial_ended"
    client.now -= 30 * DAY
    assert client.state() == "trial_ended"
    # relogio adiantado por engano: o servidor corrige quando o usuario confirma
    client.now = service.now
    client("activate", "TEST-0001")
    client.now += 3000 * DAY
    client("status")
    client.now = service.now
    assert client.state() == "check_needed"
    assert client("refresh")["status"]["state"] == "active"


def test_forged_and_replayed_answers(client, service):
    machine = client.raw("machine").strip()
    good = service.license_payload("TEST-0001", machine)
    other_key = 12345
    replay = []

    def broken(make):
        service.break_with = lambda path, text: (200, json.dumps({"license": make(json.loads(text).get("license", ""))}))

    for make in (lambda t: fake.make_token({**good, "nonce": service.requests[-1][1]["nonce"]}, other_key),
                 lambda t: fake.make_token(good), lambda t: t[:-4] + "AAAA", lambda t: "", lambda t: "x.y",
                 lambda t: "A" + t[1:],
                 lambda t: fake.make_token({k: v for k, v in good.items() if k != "check_by"})):
        broken(make)
        r = client("activate", "TEST-0001")
        assert not r["ok"] and r["status"]["state"] != "active", r
    service.break_with = lambda path, text: (replay.append(text) or (200, text))
    assert client("activate", "TEST-0001")["ok"]
    pass_time(client, service, 40)
    service.break_with = lambda path, text: (200, replay[0])
    r = client("refresh")
    assert not r["ok"] and r["status"]["state"] == "check_needed"


@pytest.mark.parametrize("answer", [(500, "x"), (502, "<html>"), (200, "<html>portal</html>"), (404, "{}"),
                                    (403, "<html>proxy</html>"), (200, "[]"), (403, "[]")])
def test_server_in_trouble_never_takes_the_license(client, service, answer):
    client("activate", "TEST-0001")
    pass_time(client, service, 1)
    service.break_with = lambda path, text: answer
    r = client("tick")
    assert not r["ok"] and r["status"]["state"] == "active" and r["status"]["problem"]


def test_file_copied_from_another_computer_or_edited(client, service):
    client("activate", "TEST-0001")
    store = client.store()
    store["token"] = fake.make_token(service.license_payload("TEST-0001", "e" * 64))
    (client.folder / "license.json").write_text(json.dumps(store))
    assert client.state() == "not_checked"
    (client.folder / "license.json").write_text("{ quebrado")
    assert client("tick")["status"]["state"] == "trial"
    assert [p.name for p in client.folder.iterdir()] == ["license.json"]


# ------------------------------------------------------------------ o asmdbg.exe com licenca

LICENSED = REPO / "build" / "core-license-test"


@pytest.fixture(scope="module")
def licensed_core(built_core):  # noqa: F811
    env = dict(os.environ, PATH=str(BUILD) + os.pathsep + os.environ["PATH"])
    cmake = str(CMAKE_BIN / "cmake.exe")
    for args in (["--preset", "debug", "-B", str(LICENSED), f"-DASMDBG_LICENSE_SERVER=http://127.0.0.1:{PORT}",
                  f"-DASMDBG_LICENSE_PUBLIC_KEY={fake.TEST_PUBLIC_KEY}"],
                 ["--build", str(LICENSED), "--target", "asmdbg", "asmdbg-console-host"]):
        r = subprocess.run([cmake, *args], cwd=REPO / "core", env=env, capture_output=True, text=True, errors="replace")
        assert r.returncode == 0, r.stdout + r.stderr
    return LICENSED / "asmdbg.exe"


@pytest.fixture
def home(tmp_path):
    return dict(os.environ, LOCALAPPDATA=str(tmp_path / "local"), ASMDBG_NEW_CONSOLE="0",
                ASMDBG_TOOLCHAIN_DIR=str(Path(os.environ["LOCALAPPDATA"]) / "asmdbg" / "toolchain"))


def cli(core, home, *args):
    r = subprocess.run([str(core), *args], env=home, capture_output=True, timeout=120)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def end_grace(home):
    """Como se a primeira abertura tivesse sido ha 10 dias, sem nunca ter conexao."""
    path = Path(home["LOCALAPPDATA"]) / "asmdbg" / "license" / "license.json"
    store = json.loads(path.read_text(encoding="utf-8"))
    store["first_run"] -= 10 * DAY
    store["last_try"] = 0
    path.write_text(json.dumps(store), encoding="utf-8")


def serve(core, home, *requests):
    p = subprocess.Popen([str(core), "serve"], env=home, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    lines = [json.dumps({"id": i, "cmd": c, "args": a}) for i, (c, a) in enumerate(requests)]
    out, _ = p.communicate("\n".join([*lines, json.dumps({"id": 99, "cmd": "quit"})]).encode() + b"\n", timeout=120)
    answers = [json.loads(x) for x in out.decode("utf-8").splitlines()]
    return {a["id"]: a for a in answers if "id" in a}, [a for a in answers if "event" in a]


def test_source_build_has_no_license(built_core, home):  # noqa: F811
    code, out, _ = cli(BUILD / "asmdbg.exe", home, "license", "status", "--json")
    assert code == 0 and json.loads(out)["status"] == {"required": False, "allowed": True}
    answers, events = serve(BUILD / "asmdbg.exe", home, ("license_status", {}))
    assert answers[0]["result"] == {"required": False, "allowed": True}
    assert not [e for e in events if e["event"] == "license"]
    assert not (Path(home["LOCALAPPDATA"]) / "asmdbg" / "license").exists()


def test_blocked_program_does_no_work(licensed_core, home, tmp_path):
    root = tmp_path / "p"
    project = ("new", "demo", "--dir", str(root), "--main", "c", "--platform", "windows")
    assert cli(licensed_core, home, *project)[0] == 0       # sem servidor: os tres primeiros dias
    demo = str(root / "demo")
    assert cli(licensed_core, home, "tools", "build", demo)[0] == 0
    end_grace(home)
    toml = str(root / "demo" / "asmdbg.toml")
    for args in (("check", "--config", toml), ("run", "x.exe"), ("link", "x.obj"), ("new", "outro", "--dir", str(root)),
                 ("tools", "build", demo), ("tools", "configure", demo), ("timeflow", "build", demo)):
        code, _, err = cli(licensed_core, home, *args)
        assert code == 2 and "Conecte à internet" in err, (args, err)
    assert not (root / "outro").exists()
    assert cli(licensed_core, home, "--version")[0] == 0
    assert cli(licensed_core, home, "tools", "status")[1]
    main = str(root / "demo" / "src" / "main.c")
    answers, _ = serve(licensed_core, home, ("open", {"folder": demo}), ("tools_status", {}), ("license_status", {}),
                       ("docs_status", {}), ("break_list", {}),
                       ("check", {}), ("run", {}), ("start", {}), ("cont", {}), ("memory", {"addr": "0", "size": 4}),
                       ("evaluate", {"expr": "1"}), ("console", {"command": "info files"}), ("run_nodebug", {}),
                       ("flow_open", {"path": main}), ("flow_x64_start", {"program": "x"}), ("attach", {"pid": 1}))
    assert all(answers[i]["ok"] for i in range(5)), answers
    assert answers[2]["result"]["state"] == "first_check_needed"
    for i in range(5, 16):
        assert not answers[i]["ok"] and "Conecte à internet" in answers[i]["error"], (i, answers[i])


def test_licensed_program_end_to_end(licensed_core, home, tmp_path):
    service = fake.LicenseService()
    server = fake.start(service, PORT)
    try:
        code, out, _ = cli(licensed_core, home, "license", "activate", "TEST-0001", "--json")
        assert code == 0 and json.loads(out)["status"]["state"] == "active"
        root = tmp_path / "p"
        assert cli(licensed_core, home, "new", "demo", "--dir", str(root), "--main", "c", "--platform", "windows")[0] == 0
        assert cli(licensed_core, home, "tools", "build", str(root / "demo"))[0] == 0
        answers, _ = serve(licensed_core, home, ("open", {"folder": str(root / "demo")}), ("check", {}), ("start", {}),
                           ("kill", {}))
        assert all(answers[i]["ok"] for i in range(4)), answers
        assert cli(licensed_core, home, "license", "deactivate")[0] == 0
        assert service.keys["TEST-0001"]["machines"] == set()
        assert cli(licensed_core, home, "license", "import")[0] == 2       # uso errado: mostra a ajuda
    finally:
        server.shutdown()
        server.server_close()


def test_server_process_starts_the_trial_and_tells_the_ui(licensed_core, home):
    server = fake.start(fake.LicenseService(), PORT)
    p = subprocess.Popen([str(licensed_core), "serve"], env=home, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    try:
        assert json.loads(p.stdout.readline())["event"] == "hello"
        event = json.loads(p.stdout.readline())
        assert event["event"] == "license" and event["state"] == "trial" and event["allowed"]
    finally:
        p.stdin.close()
        p.wait(20)
        p.stdout.close()
        server.shutdown()
        server.server_close()


@pytest.mark.parametrize("args", [["-DASMDBG_LICENSE_SERVER=https://x.com"],
                                  ["-DASMDBG_LICENSE_SERVER=http://x.com", f"-DASMDBG_LICENSE_PUBLIC_KEY={'a' * 128}"],
                                  [f"-DASMDBG_LICENSE_PUBLIC_KEY={'a' * 128}"],
                                  ["-DASMDBG_STORE_ID=9ABC", "-DASMDBG_LICENSE_SERVER=https://x.com",
                                   f"-DASMDBG_LICENSE_PUBLIC_KEY={'a' * 128}"]])
def test_half_configured_license_does_not_build(built_core, tmp_path, args):  # noqa: F811
    r = subprocess.run([str(CMAKE_BIN / "cmake.exe"), "--preset", "debug", "-B", str(tmp_path / "b"), *args], cwd=REPO / "core",
                       capture_output=True, text=True, errors="replace")
    assert r.returncode != 0 and "ASMDBG_LICENSE_" in r.stderr
