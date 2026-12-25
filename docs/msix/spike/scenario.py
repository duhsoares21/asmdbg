"""CM7a: usa o asmdbg do pacote de ponta a ponta (criar, compilar, analisar, depurar, gravar com o TimeFlow).

  python docs/msix/spike/scenario.py PASTA_DE_TRABALHO

ASMDBG_TOOLCHAIN_DIR escolhe a toolchain. A pasta de trabalho e recriada; use uma dentro de build/cm7a.
Cada linha impressa e uma etapa e o que ela respondeu.
"""

from __future__ import annotations

import json
import os
import queue
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
CORE = Path(os.environ["LOCALAPPDATA"]) / "Microsoft" / "WindowsApps" / "asmdbg-cm7a.exe"


class Server:
    def __init__(self) -> None:
        self.process = subprocess.Popen([str(CORE), "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        text=True, encoding="utf-8", env=dict(os.environ, ASMDBG_NEW_CONSOLE="0"))
        self.lines: queue.Queue = queue.Queue()
        self.next_id = 0
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        for line in self.process.stdout:
            if line.startswith("{"):
                self.lines.put(json.loads(line))
        self.lines.put(None)

    def call(self, cmd: str, **args):
        self.next_id += 1
        self.process.stdin.write(json.dumps({"id": self.next_id, "cmd": cmd, "args": args}) + "\n")
        self.process.stdin.flush()
        while True:
            message = self.lines.get(timeout=60)
            if message is None:
                return "o servidor saiu"
            if message.get("id") == self.next_id:
                return message["result"] if message["ok"] else "ERRO " + message["error"]

    def close(self) -> None:
        self.process.stdin.close()
        try:
            self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()


def core(*args) -> tuple[int, str]:
    result = subprocess.run([str(CORE), *map(str, args)], capture_output=True, text=True, encoding="utf-8",
                            errors="replace", timeout=280)
    return result.returncode, (result.stdout + result.stderr).strip()


def tail(text: str) -> str:
    return " / ".join(line.strip() for line in text.splitlines()[-4:])[:500]


def debug(root: Path, source: Path, text: str) -> None:
    line = next(n for n, row in enumerate(source.read_text(encoding="utf-8").splitlines(), 1) if text in row)
    server = Server()
    try:
        opened = server.call("open", folder=str(root))
        print("  open:", opened if isinstance(opened, str) else opened.get("program"))
        found = server.call("check")
        print("  check:", found if isinstance(found, str) else f"{len(found['findings'])} achados")
        print("  break:", str(server.call("break_set", file=str(source), line=line))[:200])
        stop = server.call("run")
        print("  run:", stop if isinstance(stop, str) else (stop.get("reason"), stop.get("state", {}).get("location")))
        print("  evaluate:", str(server.call("evaluate", expr="1+2"))[:200])
        print("  kill:", str(server.call("kill"))[:200])
    finally:
        server.close()


def timeflow(work: Path) -> None:
    root = work / "timeflowgui"
    shutil.copytree(REPO / "examples" / "timeflowgui", root)
    source = root / "src" / "frames.asm"
    line = next(n for n, row in enumerate(source.read_text(encoding="utf-8").splitlines(), 1)
                if row.strip().startswith(".frame:"))
    code, out = core("timeflow", "build", root, "--frame", f"{source}:{line}")
    print("timeflow build:", code, tail(out))
    if code != 0:
        return
    server = Server()
    try:
        program = out.splitlines()[-1].removeprefix("programa: ")
        started = server.call("flow_x64_start", program=program, args=["60", "0"], ring_mb=64, screen=30)
        print("  start:", str(started)[:200])
        time.sleep(2)
        live = server.call("flow_x64_live", max_width=160)
        print("  live:", live if isinstance(live, str) else
              {k: live[k] for k in ("frames", "captures_taken", "capture_failures", "seconds") if k in live})
        paused = server.call("flow_x64_pause")
        print("  pause:", str(paused)[:200])
        saved = work / "gravacao.tflow"
        print("  save:", str(server.call("flow_save", path=str(saved)))[:200], saved.exists())
        print("  stop:", str(server.call("flow_x64_stop"))[:200])
    finally:
        server.close()


def main() -> None:
    work = Path(sys.argv[1]).resolve()
    if REPO / "build" / "cm7a" not in work.parents:
        raise SystemExit("use uma pasta dentro de build/cm7a")
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    for name, language, source, text in (("emc", "only-c", "main.c", "puts("), ("emasm", "asm", "main.asm", "call")):
        code, out = core("new", name, "--dir", work, "--platform", "windows", "--main", language)
        print(f"new {name}:", code, tail(out))
        root = work / name
        code, out = core("tools", "configure", root)
        print("configure:", code, tail(out))
        code, out = core("tools", "build", root)
        print("build:", code, tail(out))
        if code == 0:
            debug(root, root / "src" / source, text)
    timeflow(work)


if __name__ == "__main__":
    main()
