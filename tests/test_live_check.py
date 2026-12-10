"""E6: analise ao digitar - o texto ainda nao salvo do editor e analisado no lugar do arquivo."""

from __future__ import annotations

import io
from pathlib import Path

from asmdbg.ui.server import Server
from test_parser import needs_nasm

MAIN = """%include "defs.inc"
global main
extern puts
section .text
main:
    sub rsp, 40
    call puts
    add rsp, 40
    ret
"""


@needs_nasm
def test_check_uses_unsaved_text(tmp_path):
    (tmp_path / "defs.inc").write_text("%define X 1\n")
    (tmp_path / "main.asm").write_text(MAIN)
    (tmp_path / "asmdbg.toml").write_text('sources = ["main.asm"]\ndefault_abi = "win64"\ninternal_abi = "win64"\n'
                                          'known_externs = ["puts"]\n')
    srv = Server(out=io.StringIO())
    srv.cmd_open(config=str(tmp_path / "asmdbg.toml"))
    assert [f["id"] for f in srv.cmd_check()["findings"]] == []
    bad = MAIN.replace("    sub rsp, 40\n", "    sub rsp, 32\n").replace("    add rsp, 40\n", "    add rsp, 32\n")
    res = srv.cmd_check(texts={str(tmp_path / "main.asm"): bad})
    found = [(f["id"], f["location"]["line"], Path(f["path"]).name) for f in res["findings"]]
    assert ("STK001", 7, "main.asm") in found, found            # call com rsp desalinhado, na linha do editor
    assert (tmp_path / "main.asm").read_text() == MAIN           # o arquivo do disco nao muda
    assert not list(tmp_path.glob("asmdbg-live-*"))
    # erro de montagem no texto do editor: BLD001 aponta o arquivo original, nao a copia temporaria
    res = srv.cmd_check(texts={str(tmp_path / "main.asm"): MAIN.replace("    ret\n", "    movx eax, 1\n    ret\n")})
    msgs = [f for f in res["findings"] if f["id"] == "BLD001"]
    assert msgs and "asmdbg-live" not in str(msgs[0]) and Path(msgs[0]["path"]).name == "main.asm"
    # sem texto: volta ao disco
    assert [f["id"] for f in srv.cmd_check()["findings"]] == []
