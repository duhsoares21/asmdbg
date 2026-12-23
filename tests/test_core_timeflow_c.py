"""TimeFlow, phase FX4a: recording C units (gcc -S into the same instrumentation as NASM).

examples/restartdemoc is examples/restartdemo64 with the game in C (src/main.c) and the HUD
still in NASM (src/hud.asm): ball_counter is only zeroed at the start, the frame loop leaves
it at total_balls, and in the second round setup_balls gives no speed to the ball. Both units
have a static ball_counter of their own (ball_counter@main and ball_counter@hud).

`asmdbg timeflow build` compiles each C unit with `tf-gcc` (gcc -S -masm=intel, instrumented,
assembled by GNU as) and each NASM unit with `tf-nasm`; one runtime, one map. The oracle is the
program itself (what each round prints); facts come from the C units' analysis text that
tf-gcc writes next to each object.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import re
import shutil
import struct
import subprocess
import time
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import (ASMDBG, Serve, line_of, owner, read_process,
                                          rebuilt)

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "restartdemoc"
REPORT = re.compile(r"rodada (\d+): ball_counter = (\d+) na entrada de setup_balls; "
                    r"a bola terminou em x = (\d+)")


def timeflow_build(root: Path, *extra: str) -> tuple[Path, str]:
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), *extra],
                            capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))
    return program, result.stdout + result.stderr


@pytest.fixture(scope="module")
def built(tmp_path_factory, built_core) -> tuple[Path, Path]:  # noqa: F811
    root = tmp_path_factory.mktemp("rdc") / "restartdemoc"
    shutil.copytree(EXAMPLE, root)
    program, _ = timeflow_build(root)
    return root, program


def hex32(value: int) -> str:
    return struct.pack("<I", value).hex()


def record(serve: Serve, program: Path) -> dict:
    started = serve.ok("flow_x64_start", program=str(program), ring_mb=8)
    serve.ok("flow_x64_pause", timeout_ms=10000)     # waits for the end and reads the recording
    return started


def compare(serve: Serve) -> tuple[dict, dict]:
    candidates = serve.ok("flow_segments")
    stretches = serve.ok("flow_segments", addr=candidates["suggested"])
    a, b = stretches["segments"]
    return stretches, serve.ok("flow_compare", a=a, b=b)


def test_c_units_are_instrumented(built):
    """tf-gcc leaves gcc's assembly, the instrumented text and the analysis text beside the
    object; the C unit's writes are journaled (nothing unseen)."""
    root, program = built
    objects = root / "build-timeflow" / "CMakeFiles" / "restartdemoc.dir" / "src"
    for suffix in (".tf.gcc.s", ".tf.s", ".tf.nasm"):
        assert (objects / f"main.c.obj{suffix}").is_file(), suffix
    assert (objects / "hud.asm.obj.tf.asm").is_file()
    serve = Serve()
    try:
        started = record(serve, program)
        assert started["unseen"] == 0 and started["blocks"] > 0
        end = serve.ok("flow_status")["now_tick"]
        # the values at the end are the program's: main's counter at total_balls, the HUD's
        # at its 3 balls, the ball back at x = 20 with no speed
        assert serve.ok("flow_value", symbol="ball_counter@main", tick=end)["hex"] == hex32(1)
        assert serve.ok("flow_value", symbol="ball_counter@hud", tick=end)["hex"] == hex32(3)
        assert serve.ok("flow_value", symbol="ball_x", tick=end)["hex"][:8] == hex32(20)
        assert serve.ok("flow_value", symbol="ball_speed", tick=end)["hex"][:8] == hex32(0)
        facts = serve.ok("flow_facts")["facts"]
    finally:
        serve.close()
    by_symbol: dict[str, set[str]] = {}
    for fact in facts:
        by_symbol.setdefault(fact["symbol"], set()).add(Path(fact["file"]).name)
    assert by_symbol["ball_counter@main"] == {"main.c"}
    assert by_symbol["ball_counter@hud"] == {"hud.asm"}
    source = root / "src" / "main.c"
    index = {f["line"] for f in facts if f["symbol"] == "ball_counter@main"
             and "index" in f["flags"]}
    assert line_of(source, "ball_speed[ball_counter] = SPEED;") in index
    # x++ compiled as load, add, store: the load is part of an update, not a plain read
    update = line_of(source, "ball_counter++;")
    assert any(f["line"] == update and {"read", "write"} <= set(f["flags"]) for f in facts)


def test_restart_bug_is_found_in_a_c_recording(built, tmp_path):
    root, program = built
    source = root / "src" / "main.c"
    run = subprocess.run([str(program)], capture_output=True, text=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    rounds = [tuple(map(int, m.groups())) for m in REPORT.finditer(run.stdout)]
    assert rounds == [(1, 0, 56), (2, 1, 20)], run.stdout    # the ball only moves in round 1

    serve = Serve()
    try:
        started = record(serve, program)
        assert started["facts"] > 0 and not started["has_frame"]
        stretches, result = compare(serve)
        assert stretches["function"] == "setup_round" and len(stretches["segments"]) == 2
        # only the counter: the round loop's counter differs too, but its read is half of
        # round_number++ and the value it compares is written inside each stretch
        assert [d["symbol"] for d in result["divergences"]] == ["ball_counter@main"]
        div = result["divergences"][0]
        assert div["function"] == "setup_balls"
        assert div["line"] == line_of(source, "while (ball_counter < total_balls)")
        assert div["text"] == "while (ball_counter < total_balls) {"
        assert {"index", "condition"} <= set(div["uses"])
        assert (div["a"]["hex"], div["b"]["hex"]) == (hex32(rounds[0][1]), hex32(rounds[1][1]))
        for side in ("a", "b"):
            assert not div[side]["written"]
            value = serve.ok("flow_value", symbol="ball_counter@main", tick=div[side]["tick"])
            assert value["hex"] == div[side]["hex"]
            last = serve.ok("flow_last_write", symbol="ball_counter@main", tick=div[side]["tick"])
            assert last["found"] and last["tick"] == div[side]["last_write"]["tick"]
        assert div["a"]["last_write"]["line"] == line_of(source, "ball_counter = 0;")
        b_write = div["b"]["last_write"]
        assert b_write["line"] == line_of(source, "for (ball_counter = 0;")
        assert b_write["tick"] < stretches["segments"][1]["from"]     # before B: inherited
        only = result["only"][div["only"]]
        assert only["side"] == "a" and only["function"] == "setup_balls"
        assert only["line"] == line_of(source, "ball_speed[ball_counter] = SPEED;")
        speed = next(w for w in only["writes"] if w["symbol"] == "ball_speed")
        assert speed["hex"].startswith(hex32(3))
        tflow = tmp_path / "restartc.tflow"
        serve.ok("flow_save", path=str(tflow))
    finally:
        serve.close()

    moved = tmp_path / "elsewhere" / "gravacao.tflow"
    moved.parent.mkdir()
    shutil.move(tflow, moved)
    shutil.rmtree(root)                 # project, sources and the executable are gone
    serve = Serve()
    try:
        serve.ok("flow_open", path=str(moved))
        stretches_again, again = compare(serve)
        assert stretches_again == stretches
        assert again == result
        sources = {Path(path).name for path in serve.ok("flow_sources")["sources"]}
        assert {"main.c", "hud.asm"} <= sources
    finally:
        serve.close()


def test_frame_marker_on_a_c_line(tmp_path, built_core):  # noqa: F811
    """The frame marker may be a C line: the call goes before its first instruction."""
    root = tmp_path / "restartdemoc"
    shutil.copytree(EXAMPLE, root)
    line = line_of(root / "src" / "main.c", "hud_update();")
    program, _ = timeflow_build(root, "--frame", f"src/main.c:{line}")
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=8)
        assert started["has_frame"]
        seen = []
        for _ in range(30):
            state = serve.ok("flow_x64_pause", timeout_ms=10000)["program"]
            seen.append(state["frames"])
            if not state["paused"]:                         # it may end before the request
                break
            serve.ok("flow_x64_resume")                     # stopped at the marker of a frame
        assert state["exited"] and seen[-1] == 24            # 12 frames in each of 2 rounds
        assert seen == sorted(set(seen))
    finally:
        serve.close()


def test_unit_that_cannot_be_recorded_still_builds(tmp_path, built_core):  # noqa: F811
    """Inline asm in AT&T syntax cannot go through -masm=intel: that unit is compiled as the
    rule asked, with a warning, and the program builds and runs."""
    root = tmp_path / "restartdemoc"
    shutil.copytree(EXAMPLE, root)
    (root / "src" / "extra.c").write_text(
        "int extra_value;\n"
        "void extra_touch(void) { __asm__ volatile(\"movl $1, %%eax\" ::: \"eax\"); "
        "extra_value = 1; }\n", encoding="utf-8")
    program, output = timeflow_build(root)
    assert "extra.c compilado sem gravacao do TimeFlow (asm em linha na sintaxe AT&T)" in output
    objects = root / "build-timeflow" / "CMakeFiles" / "restartdemoc.dir" / "src"
    assert not (objects / "extra.c.obj.tf.s").exists()
    assert (objects / "main.c.obj.tf.s").is_file()
    run = subprocess.run([str(program)], capture_output=True, text=True, timeout=30)
    assert run.returncode == 0 and "rodada 2: ball_counter = 1" in run.stdout


def test_c_library_built_from_source_is_not_recorded(tmp_path, built_core):  # noqa: F811
    """Phase FX4b1: C that the build compiles for a library (here a DLL from external/, like a
    game that builds its libraries from source in the same tree) is not the project's code:
    it is compiled as the rule asked, without a warning, and the DLL links (the recorder
    runtime only goes into the program). The project is the one asmdbg reads (no asmdbg.toml
    here: what the folder shows, which leaves external/ out); its own C is recorded."""
    root = tmp_path / "restartdemoc"
    shutil.copytree(EXAMPLE, root)
    (root / "asmdbg.toml").unlink()
    library = root / "external" / "counterlib"
    library.mkdir(parents=True)
    (library / "counterlib.c").write_text(
        "__declspec(dllexport) int counterlib_value;\n"
        "__declspec(dllexport) void counterlib_touch(int v) { counterlib_value = v; }\n",
        encoding="utf-8")
    cmake = root / "CMakeLists.txt"
    cmake.write_text(cmake.read_text(encoding="utf-8")
                     + "\nadd_library(counterlib SHARED external/counterlib/counterlib.c)\n"
                     "target_link_libraries(restartdemoc PRIVATE counterlib)\n", encoding="utf-8")
    program, output = timeflow_build(root)
    assert "compilado sem gravacao" not in output
    build = root / "build-timeflow"
    library_object = next(build.rglob("counterlib.c.obj"))
    assert not Path(f"{library_object}.tf.s").exists()
    assert next(build.rglob("main.c.obj.tf.s")).is_file()
    units = next(build.rglob("c-units-*.txt")).read_text(encoding="utf-8").splitlines()
    assert [Path(u).name for u in units] == ["main.c"]
    run = subprocess.run([str(program)], capture_output=True, text=True, timeout=30)
    assert run.returncode == 0 and "rodada 2: ball_counter = 1" in run.stdout


STRESS = """#include <stdlib.h>

typedef struct {
    short id;
    unsigned char flags;
    float x, y;
    double mass;
    long long ticks;
    char name[12];
    unsigned bits : 5;
    unsigned more : 11;
} Item;

Item items[8];
static Item *cursor;
static int counter;
static int limit = 2000000000;
static double total;
static unsigned char bytes[64];
static unsigned short words[16];
static long long wide[4];
static float fvals[4];
volatile int sink;

static void touch(Item *it, int n) {
    it->id = (short)n;
    it->flags ^= 1;
    it->x += 0.5f;
    it->y = it->x * 2;
    it->mass = n * 1.25;
    it->ticks += n;
    it->name[n % 11] = (char)('a' + n % 26);
    it->bits = n;
    it->more = n * 3;
}

int main(void) {
    int *heap = malloc(64 * sizeof *heap);
    for (counter = 0; counter < limit; counter++) {
        int slot = counter % 8;
        cursor = &items[slot];
        touch(cursor, counter);
        bytes[counter % 64] = (unsigned char)counter;
        words[counter % 16] += 3;
        wide[counter % 4] = (long long)counter << 33;
        fvals[counter % 4] = (float)counter / 3;
        total += fvals[counter % 4];
        items[(slot + 1) % 8] = items[slot];
        heap[counter % 64] = counter;
        sink = heap[(counter + 1) % 64];
    }
    free(heap);
    return 0;
}
"""
STRESS_SYMBOLS = {"items", "cursor", "counter", "limit", "total", "bytes", "words", "wide",
                  "fvals", "sink"}


def test_pauses_rebuild_the_memory_of_c_code(tmp_path, built_core):  # noqa: F811
    """Values of a C program (fields, bit-fields, floats, doubles, 64-bit, struct copies,
    pointers) rebuilt from the recording equal the process memory at each pause, as the
    NASM side was checked in FX3a; the ring wraps in between."""
    root = tmp_path / "cstress"
    (root / "src").mkdir(parents=True)
    (root / "src" / "main.c").write_text(STRESS, encoding="utf-8")
    (root / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\nproject(cstress LANGUAGES C)\n"
        "add_executable(cstress src/main.c)\n", encoding="utf-8")
    line = line_of(root / "src" / "main.c", "int slot = counter % 8;")
    program, _ = timeflow_build(root, "--frame", f"src/main.c:{line}")
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=1)
        assert started["has_frame"] and started["unseen"] == 0
        pid = started["pid"]
        pauses = []
        for _ in range(4):
            time.sleep(0.15)
            paused = serve.ok("flow_x64_pause")
            state = paused["program"]
            assert state["paused"]
            assert paused["read"]["unknown_blocks"] == 0 and paused["read"]["gaps"] == 0
            start, size = state["memory_start"], state["memory_size"]
            real = read_process(pid, start, size)
            recorded = rebuilt(serve, start, size)
            symbols = serve.ok("flow_symbols")["symbols"]
            differ = {owner(start + i, symbols) for i in range(size) if real[i] != recorded[i]}
            assert not differ & STRESS_SYMBOLS, differ
            counter = next(s for s in symbols if s["name"] == "counter")
            value = struct.unpack("<i", real[counter["addr"] - start:][:4])[0]
            assert value == state["frames"] - 1              # stopped before the frame's work
            pauses.append(state["chunks_started"])
            serve.ok("flow_x64_resume")
        assert max(pauses) > 16                              # the ring wrapped
        serve.ok("flow_x64_stop")
    finally:
        serve.close()
