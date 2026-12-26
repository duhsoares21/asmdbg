"""C core, phase C6: `asmdbg.exe serve` against `asmdbg serve`.

Both servers get the same requests, one at a time (each waits for its answer), and must give
the same answers and the same events: the UI talks to either without telling them apart.
Deliberate differences: no "trace" in errors, the message of a missing argument, the pid of a
program run without the debugger, and the program's own output in that mode (the Python
server let it into the protocol stream; the C server drops it). `asmdbg.exe link` writes the
.map with \n line ends. Addresses of a live process
are masked, as in test_core_gdb.

Skipped without the asmdbg toolchain (NASM, gdb, gcc).
"""
from __future__ import annotations

import importlib.util
import json
import os
import queue
import random
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 - builds core/

CORE = BUILD / "asmdbg.exe"
PYTHON = Path(sys.executable)
DEMO = REPO / "examples" / "crashdemo"
FIXTURE = REPO / "tests" / "fixtures" / "bricksmash_c524549"
NASM = Path(os.environ.get("LOCALAPPDATA", "")) / "asmdbg" / "toolchain" / "nasm-3.02" / "nasm.exe"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or not NASM.exists(),
                                reason="asmdbg toolchain not installed")

_spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
crashdemo = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(crashdemo)  # type: ignore[union-attr]


def server_argv(kind: str) -> list[str]:
    return [str(PYTHON), "-m", "asmdbg", "serve"] if kind == "py" else [str(CORE), "serve"]


def exchange(kind: str, requests: list[dict], timeout: float = 120) -> tuple[dict, list[dict]]:
    """Answers by request id, and every message in the order it came."""
    env = dict(os.environ, ASMDBG_NEW_CONSOLE="0", PYTHONIOENCODING="utf-8", PYTHONPATH=str(REPO))
    process = subprocess.Popen(server_argv(kind), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.DEVNULL, cwd=str(REPO), env=env)
    lines: queue.Queue = queue.Queue()

    def read() -> None:
        for raw in process.stdout:
            lines.put(raw.decode("utf-8", "replace"))
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()
    messages: list[dict] = []

    def wait_for(request_id) -> dict | None:
        end = time.time() + timeout
        while time.time() < end:
            try:
                line = lines.get(timeout=max(0.1, end - time.time()))
            except queue.Empty:
                break
            if line is None:
                return None
            if not line.strip().startswith("{"):
                continue                # a program's own output (Python server only)
            message = json.loads(line)
            messages.append(message)
            if message.get("id") == request_id:
                return message
        return None

    answers = {}
    try:
        for request in requests + [{"id": 9999, "cmd": "quit"}]:
            process.stdin.write((json.dumps(request) + "\n").encode("utf-8"))
            process.stdin.flush()
            answers[request["id"]] = wait_for(request["id"])
        process.wait(30)
    finally:
        if process.poll() is None:
            process.kill()
    return answers, messages


def normalized(answer):
    if answer is None:
        return None
    answer = dict(answer)
    answer.pop("trace", None)
    return without_c_only(answer)


# The lines the C side of a crash explanation adds (phase C10c, core/gdb/c_crash).
C_EXPLANATION_LINE = re.compile(r"^  (linha do C: |o crash foi dentro de |valores nesta linha: "
                                r"|assert que falhou: |mensagem do programa: |'.*' (vale NULL|= 0x))")


def without_c_explanation(text: str) -> str:
    return "\n".join(line for line in text.split("\n") if not C_EXPLANATION_LINE.match(line))


def without_c_only(value):
    """What only the C server has: the functions of the C sources in `open` and gcc's findings
    (CC*) and LOOP001 (FX5b) in `check` (phase C10a), the C lines of a crash explanation (C10c). The frozen Python
    oracle has none of them; they are tested by behaviour in tests/test_core_c_compiler.py and
    tests/test_core_c_crash.py."""
    if isinstance(value, dict):
        result = {k: without_c_only(v) for k, v in value.items()}
        if "vectors" in result:         # CM1 and CM8b: the whole vector registers in the state
            for key in ("vectors", "avx", "avx512", "wide_vectors", "masks"):
                result.pop(key, None)
        if isinstance(result.get("text"), str) and "O programa parou" in result["text"]:
            result["text"] = without_c_explanation(result["text"])
        if isinstance(result.get("functions"), list):
            result["functions"] = [f for f in result["functions"]
                                   if not str(f.get("file", "")).lower().endswith(".c")]
        if isinstance(result.get("findings"), list):
            result["findings"] = [f for f in result["findings"]
                                  if not str(f.get("id", "")).startswith(("CC", "LOOP"))]
        return result
    if isinstance(value, list):
        return [without_c_only(v) for v in value]
    return value


def masked(value):
    if isinstance(value, dict):
        return {k: masked(v) for k, v in value.items() if k != "pid"}
    if isinstance(value, list):
        # Windows loads apphelp.dll only the first time a new executable runs (the Python server's)
        return [masked(v) for v in value
                if not (isinstance(v, dict) and str(v.get("path", "")).lower().endswith("/apphelp.dll"))]
    if isinstance(value, bool):
        return value
    if isinstance(value, int) and value >= 0x10000:
        return "ADDR"
    if isinstance(value, float) and 0 < abs(value) < 1e-30:
        return "ADDR"                   # half of a heap address (it changes each run) seen as a float
    if isinstance(value, str):
        return re.sub(r"0x[0-9a-fA-F]{5,}", "0xADDR", value)
    return value


def compare(requests: list[dict], mask: bool = False, timeout: float = 120, prepare=None,
            events: bool = True) -> dict:
    if prepare:
        prepare()
    expected, expected_messages = exchange("py", requests, timeout)
    if prepare:
        prepare()
    actual, actual_messages = exchange("c", requests, timeout)
    fix = masked if mask else (lambda v: v)
    for request in requests + [{"id": 9999}]:
        rid = request["id"]
        assert expected[rid] is not None, f"Python did not answer {request}"
        assert fix(normalized(actual[rid])) == fix(normalized(expected[rid])), json.dumps(request)
    if events:
        def event_list(messages):
            return [fix(m) for m in messages if "event" in m and m["event"] != "output"]
        assert event_list(actual_messages) == event_list(expected_messages)
    return actual


def test_nasm_word_list_is_the_python_one():
    assert (REPO / "core" / "nasm" / "reserved.txt").read_bytes() == \
        (REPO / "asmdbg" / "docs" / "nasm_reserved.txt").read_bytes()


def test_project_analysis_navigation_and_completion():
    game = str(DEMO / "game.asm")
    text = (DEMO / "game.asm").read_text(encoding="utf-8")
    answers = compare([
        {"id": 1, "cmd": "open", "args": {"config": str(DEMO / "asmdbg.toml")}},
        {"id": 2, "cmd": "check"},
        {"id": 3, "cmd": "check", "args": {"texts": {game: text.replace("Step:", "Step:\n    push rbx")}}},
        {"id": 4, "cmd": "source", "args": {"path": game}},
        {"id": 5, "cmd": "nao_existe"},
        {"id": 6, "cmd": "definition", "args": {"file": game, "line": 30, "word": "Step"}},
        {"id": 7, "cmd": "references", "args": {"file": game, "line": 30, "word": "Step"}},
        {"id": 8, "cmd": "completions", "args": {"file": game, "line": 30, "text": "    call St", "col": 11}},
        {"id": 9, "cmd": "completions", "args": {"file": game, "line": 30, "text": "    mo", "col": 6}},
        {"id": 10, "cmd": "completions", "args": {"file": game, "line": 30, "text": "    mov eax, [cur", "col": 17}},
        {"id": 11, "cmd": "signature", "args": {"file": game, "name": "printf"}},
        {"id": 12, "cmd": "run_settings"},
        {"id": 13, "cmd": "break_set", "args": {"file": game, "line": 22}},
        {"id": 14, "cmd": "break_list"},
        {"id": 15, "cmd": "tools_status"},
        {"id": 16, "cmd": "docs_search", "args": {"query": "printf", "limit": 3}},
    ])
    # the unsaved text was analysed instead of the file
    assert answers[2]["result"]["findings"] != answers[3]["result"]["findings"]


def test_project_changes_from_the_ui(tmp_path):
    work = tmp_path / "demo"
    game = str(work / "game.asm")

    def fresh_copy():
        if work.exists():
            shutil.rmtree(work)
        shutil.copytree(DEMO, work, ignore=shutil.ignore_patterns("build*", ".asmdbg"))

    requests = [
        {"id": 1, "cmd": "open", "args": {"config": str(work / "asmdbg.toml")}},
        {"id": 2, "cmd": "suppress", "args": {"key": "game.asm:Step", "rule": "STK001"}},
        {"id": 3, "cmd": "suppress", "args": {"key": "game.asm:Step", "rule": "STK001", "remove": True}},
        {"id": 4, "cmd": "suppress", "args": {"key": "semdoispontos", "rule": "STK001"}},
        {"id": 5, "cmd": "suppress", "args": {"key": "a:b", "rule": "XYZ999"}},
        {"id": 6, "cmd": "suppress", "args": {"key": "a:b", "rule": "STK001", "remove": True}},
        {"id": 7, "cmd": "run_settings", "args": {"args": ["um", "dois tres"], "workdir": ".", "save": True}},
        {"id": 8, "cmd": "run_settings"},
        {"id": 9, "cmd": "run_settings", "args": {"workdir": "naoexiste", "save": True}},
        {"id": 10, "cmd": "build_type", "args": {"build_type": "Release"}},
        {"id": 11, "cmd": "build_type", "args": {"build_type": "Xyz"}},
        {"id": 12, "cmd": "reload"},
        {"id": 13, "cmd": "set_program", "args": {"program": str(work / "x.exe")}},
        {"id": 14, "cmd": "check"},
        {"id": 15, "cmd": "definition", "args": {"file": game, "line": 1, "word": "GameLoop"}},
    ]
    compare(requests, prepare=fresh_copy)


def test_navigation_on_a_real_project():
    rng = random.Random(6)
    # from C files the C server resolves names as C does (phase C10c, tests/test_core_c_navigate.py)
    files = sorted(p for p in FIXTURE.rglob("*") if p.suffix.lower() in (".asm", ".inc")
                   and "cmake-build" not in str(p))
    requests = [{"id": 1, "cmd": "open", "args": {"folder": str(FIXTURE)}}]
    for path in rng.sample(files, 8):
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        for _ in range(5):
            if not lines:
                break
            n = rng.randrange(len(lines))
            words = re.findall(r"[%.\w$@?]+", lines[n])
            if words:
                word = rng.choice(words)
                for cmd in ("definition", "references"):
                    requests.append({"id": len(requests) + 1, "cmd": cmd,
                                     "args": {"file": str(path), "line": n + 1, "word": word}})
                requests.append({"id": len(requests) + 1, "cmd": "signature",
                                 "args": {"file": str(path), "name": word}})
            requests.append({"id": len(requests) + 1, "cmd": "completions",
                             "args": {"file": str(path), "line": n + 1, "text": lines[n],
                                      "col": rng.randrange(len(lines[n]) + 1)}})
    compare(requests)


NEW_PROJECTS = r"""
import sys
from pathlib import Path
from asmdbg.newproject import NewProjectOptions, create
base = Path(sys.argv[1])
i = 0
for kind in ("cli", "gui"):
    for main_lang, wrapper, sample in (("asm", False, True), ("c", True, False), ("asm", True, True)):
        i += 1
        create(NewProjectOptions(name=f"p{i}", location=base, platforms=("windows", "linux"),
                                 main_lang=main_lang, wrapper=wrapper, sample=sample, git=False,
                                 toml=i % 2 == 0, kind=kind, platform_inc=i % 3 == 0))
for kind in ("com", "exe"):
    i += 1
    create(NewProjectOptions(name=f"p{i}", location=base, platforms=("windows",), main_lang="asm",
                             wrapper=False, sample=True, git=False, toml=True, kind=kind,
                             platform_inc=False))
"""


def test_projects_found_in_folders(tmp_path):
    subprocess.run([str(PYTHON), "-c", NEW_PROJECTS, str(tmp_path)], check=True, cwd=str(REPO))
    requests = []
    for folder in [*sorted(p for p in tmp_path.iterdir() if p.is_dir()), FIXTURE, DEMO]:
        for cmd, args in (("open", {"folder": str(folder)}), ("check", {}), ("run_settings", {})):
            requests.append({"id": len(requests) + 1, "cmd": cmd, "args": args})
    compare(requests)


@pytest.mark.skipif(crashdemo.find_gcc() is None, reason="needs the MinGW gcc")
def test_gdb_session(tmp_path):
    exe = crashdemo.build(tmp_path / "bad")
    game = str(DEMO / "game.asm")
    compare([
        {"id": 1, "cmd": "open", "args": {"config": str(DEMO / "asmdbg.toml"), "program": str(exe)}},
        {"id": 2, "cmd": "break_set", "args": {"file": game, "line": 22}},
        {"id": 3, "cmd": "run"},
        {"id": 4, "cmd": "next"},
        {"id": 5, "cmd": "symbol", "args": {"name": "current"}},
        {"id": 6, "cmd": "step"},
        {"id": 7, "cmd": "state"},
        {"id": 8, "cmd": "evaluate", "args": {"expr": "$rsp"}},
        {"id": 9, "cmd": "memory", "args": {"addr": "0x0", "size": 16}},
        {"id": 10, "cmd": "finish"},
        {"id": 11, "cmd": "explain"},
        {"id": 12, "cmd": "stepi"},
        {"id": 13, "cmd": "cont"},
        {"id": 14, "cmd": "libraries"},
        {"id": 15, "cmd": "source", "args": {"path": game}},
        {"id": 16, "cmd": "kill"},
        {"id": 17, "cmd": "align_check"},
        {"id": 18, "cmd": "kill"},
        {"id": 19, "cmd": "watch", "args": {"symbol": "current"}},
        {"id": 20, "cmd": "console", "args": {"command": "info breakpoints"}},
        {"id": 21, "cmd": "run_nodebug"},
    ], mask=True, events=False)


VECTOR_PROGRAM = r"""
#include <emmintrin.h>
void stop_here(void) { __asm__ volatile("nop"); }
int main(void) {
    static const unsigned char bytes[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0xF0 };
    __asm__ volatile("movdqu %0, %%xmm9\n\tpxor %%xmm3, %%xmm3\n\tcall stop_here\n"
                     : : "m"(bytes) : "xmm9", "xmm3");
    return 0;
}
"""


@pytest.mark.skipif(crashdemo.find_gcc() is None, reason="needs the MinGW gcc")
def test_state_has_the_whole_xmm_registers(tmp_path):
    source = tmp_path / "vetores.c"
    source.write_text(VECTOR_PROGRAM, encoding="utf-8")
    exe = tmp_path / "vetores.exe"
    gcc = Path(crashdemo.find_gcc())
    subprocess.run([str(gcc), "-g", "-O0", "-o", str(exe), str(source)], check=True,
                   env=dict(os.environ, PATH=str(gcc.parent) + os.pathsep + os.environ["PATH"]))
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"program": str(exe)}},
        {"id": 2, "cmd": "break_set", "args": {"symbol": "stop_here"}},
        {"id": 3, "cmd": "break_set", "args": {"file": str(source), "line": 3}},
        {"id": 4, "cmd": "run"},
        {"id": 5, "cmd": "state"},
        {"id": 6, "cmd": "kill"},
    ])
    vectors = {v["name"]: v["hex"] for v in answers[5]["result"]["vectors"]}
    assert sorted(vectors) == sorted(f"xmm{n}" for n in range(16))
    assert vectors["xmm9"] == "f00f0e0d0c0b0a090807060504030201"
    assert vectors["xmm3"] == "0" * 32
    assert all(len(v) == 32 for v in vectors.values())


DOS_PROGRAM = """bits 16
org 100h

start:
    mov ax, 3
    int 10h
    mov ah, 0Eh
    mov al, 'A'
    int 10h
    mov word [var], 1234h
    push word [var]
    pop bx
    mov ah, 0
    int 16h
    mov [key], al
    mov ah, 09h
    mov dx, msg
    int 21h
    inc word [var]
fim:
    mov ax, 4C00h
    int 21h

var dw 0
key db 0
msg db 'ok$'
"""


def test_dos_session(tmp_path):
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "build").mkdir()
    source = root / "src" / "main.asm"
    source.write_text(DOS_PROGRAM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    subprocess.run([str(NASM), "-f", "bin", "-o", str(root / "build" / "prog.com"), str(source)], check=True)
    compare([
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "int_break", "args": {"int": 0x21, "ah": 9}},
        {"id": 3, "cmd": "watch", "args": {"symbol": "var", "kind": "write"}},
        {"id": 4, "cmd": "dos_debug_list"},
        {"id": 5, "cmd": "break_set", "args": {"file": str(source), "line": 5}},
        {"id": 6, "cmd": "run"},
        {"id": 7, "cmd": "dos_key", "args": {"text": "z"}},
        {"id": 8, "cmd": "cont"},
        {"id": 9, "cmd": "cont"},
        {"id": 10, "cmd": "back", "args": {"what": "line"}},
        {"id": 11, "cmd": "history", "args": {"limit": 4}},
        {"id": 12, "cmd": "dos_screen"},
        {"id": 13, "cmd": "explain"},
        {"id": 14, "cmd": "step"},
        {"id": 15, "cmd": "stepi"},
        {"id": 16, "cmd": "nexti"},
        {"id": 17, "cmd": "evaluate", "args": {"expr": "ax"}},
        {"id": 18, "cmd": "memory", "args": {"addr": 256, "size": 8}},
        {"id": 19, "cmd": "symbol", "args": {"name": "var"}},
        {"id": 20, "cmd": "back", "args": {"what": "xx"}},
        {"id": 21, "cmd": "cont"},
        {"id": 22, "cmd": "source", "args": {"path": str(source)}},
        {"id": 23, "cmd": "dos_speed", "args": {"speed": 50}},
        {"id": 24, "cmd": "dos_font"},
        {"id": 25, "cmd": "kill"},
        {"id": 26, "cmd": "check"},
    ])


def test_link_command_matches(tmp_path):
    objects = []
    for name, text in (("a", "segment code\n..start:\n    call far f\n    mov ax, 4C00h\n    int 21h\n"
                              "extern f\nsegment stack stack\n    resb 256\n"),
                       ("b", "global f\nsegment code2\nf:\n    retf\n")):
        source = tmp_path / f"{name}.asm"
        source.write_text(text, encoding="utf-8")
        subprocess.run([str(NASM), "-f", "obj", "-o", str(tmp_path / f"{name}.obj"), str(source)], check=True)
        objects.append(str(tmp_path / f"{name}.obj"))
    for extra in ([], ["--info"]):
        results = []
        for argv in ([str(PYTHON), "-m", "asmdbg", "link"], [str(CORE), "link"]):
            for f in tmp_path.glob("a.*"):
                if f.suffix in (".exe", ".map"):
                    f.unlink()
            run = subprocess.run([*argv, *objects, *extra], capture_output=True, cwd=str(REPO))
            # the map is text: Python writes it with \r\n, the C linker with \n (as check -o)
            produced = {f.name: f.read_bytes().replace(b"\r\n", b"\n") for f in tmp_path.glob("a.*")
                        if f.suffix in (".exe", ".map")}
            results.append((run.returncode, run.stdout.replace(b"\r\n", b"\n"), run.stderr, produced))
        assert results[1] == results[0]


def test_docs_commands(tmp_path, monkeypatch):
    """The C server reads docs.index, the Python one docs.sqlite (both written by write_sample):
    same answers. "path" names each one's file. A folder with only the docs.sqlite of asmdbg
    0.4 counts as not installed (the install button builds docs.index again)."""
    from tests.test_core_docs import write_sample

    write_sample(tmp_path)
    monkeypatch.setenv("ASMDBG_DOCS_DIR", str(tmp_path))
    requests = [
        {"id": 1, "cmd": "docs_status"},
        {"id": 2, "cmd": "docs_search", "args": {"query": "initialize sdl"}},
        {"id": 3, "cmd": "docs_search", "args": {"query": "db", "limit": 1, "library": "nasm"}},
        {"id": 4, "cmd": "docs_page", "args": {"id": "sdl3/SDL_Init"}},
        {"id": 5, "cmd": "docs_page", "args": {"id": "nao/existe"}},
        {"id": 6, "cmd": "docs_lookup", "args": {"word": "SDL_Init"}},
        {"id": 7, "cmd": "docs_lookup", "args": {"word": "nada"}},
    ]
    expected, _ = exchange("py", requests)
    actual, _ = exchange("c", requests)
    assert expected[1]["result"].pop("path").endswith("docs.sqlite")
    assert actual[1]["result"].pop("path").endswith("docs.index")
    for request in requests:
        assert normalized(actual[request["id"]]) == normalized(expected[request["id"]]), request
    assert actual[1]["result"]["installed"] and actual[1]["result"]["missing_sources"]

    (tmp_path / "docs.index").unlink()
    only_old, _ = exchange("c", [{"id": 1, "cmd": "docs_status"}])
    assert only_old[1]["result"]["installed"] is False
    monkeypatch.setenv("ASMDBG_DOCS_DIR", str(tmp_path / "vazia"))
    answers, _ = exchange("c", [{"id": 1, "cmd": "docs_status"}, {"id": 2, "cmd": "docs_search",
                                                                  "args": {"query": "x"}}])
    assert answers[1]["result"]["installed"] is False
    assert "nao existe: rode 'asmdbg docs build'" in answers[2]["error"]
