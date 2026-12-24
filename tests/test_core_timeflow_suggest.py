"""TimeFlow: the frame marker asmdbg suggests (analysis/frame_marker), on a project shaped like
a game whose code calls SDL through SysV wrappers (`%define SDL_RenderPresent
SDL_RenderPresent_sysv`) and restarts a level with a jump to the start of another function.

The main loop is the one that calls the wrapper of SDL_RenderPresent; `jmp LoadLevel` at the end
of GameLoop goes back to the start of another function, so it is not a loop even though it
spans more lines than the main loop. Only the analysis runs: nothing is built.
"""
from __future__ import annotations

from pathlib import Path

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import Serve, line_of

WINDOW = """bits 64
default rel
extern SDL_PollEvent_sysv
extern SDL_RenderPresent_sysv
%define SDL_PollEvent SDL_PollEvent_sysv
%define SDL_RenderPresent SDL_RenderPresent_sysv
extern GameLoop
global main

section .bss
running resd 1

section .text
main:
    sub rsp, 40
.main_loop:
    call SDL_PollEvent
    call GameLoop
    call SDL_RenderPresent
    cmp dword [running], 0
    jne .main_loop
    add rsp, 40
    ret
"""

# GameLoop and its helpers are long on purpose: from LoadLevel to the `jmp LoadLevel` there are
# more lines than in the main loop
GAME = """bits 64
default rel
extern SDL_Delay
global GameLoop

section .bss
level resd 1
score resd 1

section .text
LoadLevel:
    mov dword [score], 0
    call SDL_Delay
""" + "".join(f"    mov dword [score], {n}\n" for n in range(30)) + """    ret

GameLoop:
    inc dword [score]
""" + "".join(f"    add dword [score], {n}\n" for n in range(30)) + """    cmp dword [score], 100
    jb .done
    inc dword [level]
    jmp LoadLevel
.done:
    ret
"""

TOML = """sources = ["src/**/*.asm"]
include_dirs = []
defines = ["WIN32"]
c_sources = []
entry_points = ["main"]
default_abi = "win64"
internal_abi = "win64"
known_externs = ["SDL_PollEvent_sysv", "SDL_RenderPresent_sysv", "SDL_Delay"]
"""


def suggest(root: Path, window_text: str) -> tuple[Path, dict]:
    (root / "src").mkdir(parents=True)
    (root / "asmdbg.toml").write_text(TOML, encoding="utf-8")
    window = root / "src" / "window.asm"
    window.write_text(window_text, encoding="utf-8")
    (root / "src" / "game.asm").write_text(GAME, encoding="utf-8")
    serve = Serve()
    try:
        serve.ok("open", folder=str(root))
        return window, serve.ok("flow_x64_suggest")
    finally:
        serve.close()


def test_the_wrapper_of_render_present_shows_the_frame(tmp_path, built_core):  # noqa: F811
    window, suggestion = suggest(tmp_path / "game", WINDOW)
    assert Path(suggestion["file"]) == window
    assert suggestion["line"] == line_of(window, ".main_loop:")
    assert suggestion["label"] == "main.main_loop"
    assert suggestion["shows"] == "SDL_RenderPresent_sysv"


def test_a_jump_to_another_function_is_not_a_loop(tmp_path, built_core):  # noqa: F811
    # without the call that shows the frame the widest loop wins: the main loop, not the
    # (wider) stretch from LoadLevel to the `jmp LoadLevel` of GameLoop
    window, suggestion = suggest(tmp_path / "game", WINDOW.replace("    call SDL_RenderPresent\n", ""))
    assert Path(suggestion["file"]) == window
    assert suggestion["label"] == "main.main_loop" and suggestion["shows"] is None


def test_every_loop_is_a_candidate_the_suggested_first(tmp_path, built_core):  # noqa: F811
    # FX4e: the selector of the Gravar options lists every loop with calls; a short wait loop
    # that only sleeps comes after the main loop (which shows the frame), one entry per label
    text = WINDOW.replace("    add rsp, 40\n", """.wait:
    call SDL_PollEvent
    cmp dword [running], 0
    je .wait
    jmp .wait
    add rsp, 40
""")
    window, suggestion = suggest(tmp_path / "game", text)
    candidates = suggestion["candidates"]
    assert [c["label"] for c in candidates] == ["main.main_loop", "main.wait"]
    assert {k: suggestion[k] for k in ("file", "line", "label", "shows", "span")} == candidates[0]
    assert candidates[0]["shows"] == "SDL_RenderPresent_sysv" and candidates[1]["shows"] is None
    assert candidates[1]["line"] == line_of(window, ".wait:")
    assert Path(candidates[1]["file"]) == window
    # the wider of the two jumps back to .wait
    assert candidates[1]["span"] == 4
