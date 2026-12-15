"""C core, phase C1 (core/base): builds core/ with the asmdbg toolchain, runs its C tests
through CTest, and compares the C JSON and TOML code with Python's json and tomllib, byte
for byte, through core/tests/value_tool.

Skipped when the toolchain (asmdbg tools install) is not present.
"""
import json
import math
import os
import random
import subprocess
import tomllib
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent
CORE = REPO / "core"
BUILD = REPO / "build" / "core-debug"
TOOLCHAIN = Path(os.environ.get("LOCALAPPDATA", "")) / "asmdbg" / "toolchain"
CMAKE_BIN = TOOLCHAIN / "cmake-4.5.1" / "bin"
VALUE_TOOL = BUILD / "tests" / "value_tool.exe"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")


@pytest.fixture(scope="module", autouse=True)
def built_core():
    for args in (["--preset", "debug"], ["--build", "--preset", "debug"]):
        result = subprocess.run([str(CMAKE_BIN / "cmake.exe"), *args], cwd=CORE,
                                capture_output=True, text=True, errors="replace")
        assert result.returncode == 0, result.stdout + result.stderr


def test_c_tests_pass():
    result = subprocess.run([str(CMAKE_BIN / "ctest.exe"), "--preset", "debug"], cwd=CORE,
                            capture_output=True, text=True, errors="replace")
    assert result.returncode == 0, result.stdout + result.stderr


def run_value_tool(*args: str) -> str:
    result = subprocess.run([str(VALUE_TOOL), *args], capture_output=True)
    assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
    return result.stdout.decode("utf-8")


def repository_toml_files() -> list[Path]:
    skipped = {".venv", "build", "dist", "node_modules", ".git"}
    return sorted(p for p in REPO.rglob("*.toml") if not skipped & set(p.relative_to(REPO).parts))


@pytest.mark.parametrize("path", repository_toml_files(), ids=lambda p: p.relative_to(REPO).as_posix())
def test_toml_matches_tomllib(path: Path):
    with path.open("rb") as f:
        expected = json.dumps(tomllib.load(f), ensure_ascii=False)
    assert run_value_tool("toml", str(path)) == expected


def random_floats(count: int) -> list[float]:
    rng = random.Random(1215)
    numbers = [0.0, -0.0, 1.0, 0.1, 1e16, 1e-5, 9.999999999999999e15, 5e-324, 1.7976931348623157e308]
    while len(numbers) < count:
        kind = rng.randrange(3)
        if kind == 0:
            numbers.append(rng.uniform(-1e6, 1e6))
        elif kind == 1:
            numbers.append(rng.random() * 10 ** rng.randrange(-30, 30))
        else:
            numbers.append(rng.choice([1, -1]) * math.ldexp(rng.random(), rng.randrange(-1074, 1024)))
    return numbers


DOCUMENTS = {
    "protocol": {"event": "hello", "version": "0.4.1", "id": 3, "ok": True, "error": None,
                 "registers": [{"name": "rax", "value": 18446744073709551615, "changed": False},
                               {"name": "rsp", "value": 6422016, "changed": True}],
                 "text": "acentuação \"aspas\" \\ \t\n\u0001 \U0001F600"},
    "nested": {"a": [[], {}, [[1, [2, {"b": []}]]]], "": {"": ""}},
    "floats": random_floats(3000),
    "integers": [0, -1, 2**63 - 1, -(2**63), 2**64 - 1, 10**15],
}


@pytest.mark.parametrize("name", DOCUMENTS)
@pytest.mark.parametrize("indent", [None, 1, 2])
def test_json_matches_python(tmp_path: Path, name: str, indent: int | None):
    path = tmp_path / f"{name}.json"
    path.write_text(json.dumps(DOCUMENTS[name], ensure_ascii=False), encoding="utf-8")
    expected = json.dumps(DOCUMENTS[name], ensure_ascii=False, indent=indent)
    assert run_value_tool("json", str(indent or 0), str(path)) == expected
