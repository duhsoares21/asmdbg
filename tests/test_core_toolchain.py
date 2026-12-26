"""C core, phase C8a (core/toolchain): `asmdbg.exe tools` against `asmdbg tools`.

The pinned packages, the installation (from a local HTTP server, so no network), the status,
the choice of the build folder, the CMake configure and build with the real toolchain, the
resource rule (rcwrap) and the DOS build. Deliberate differences: the .rc rule calls
`asmdbg.exe rcwrap` instead of `python rcwrap.py`, and a build folder whose rule names another
executable is configured again; a failed extraction removes its .part folder.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import functools
import hashlib
import http.server
import io
import json
import os
import random
import re
import shutil
import subprocess
import sys
import threading
import zipfile
from pathlib import Path

import pytest

from asmdbg.toolchain import packages
from asmdbg.toolchain.packages import Package
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, TOOLCHAIN, built_core  # noqa: F401
from tests.test_core_server import compare

CORE = BUILD / "asmdbg.exe"
TOOL = BUILD / "tests" / "toolchain_tool.exe"
PYTHON = Path(sys.executable)
NASM = TOOLCHAIN / "nasm-3.02" / "nasm.exe"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or not NASM.exists(),
                                reason="asmdbg toolchain not installed")


def run(argv: list, env: dict | None = None, cwd: Path = REPO) -> subprocess.CompletedProcess:
    full = dict(os.environ, PYTHONPATH=str(REPO), PYTHONIOENCODING="utf-8", **(env or {}))
    result = subprocess.run([str(a) for a in argv], capture_output=True, cwd=str(cwd), env=full)
    result.stdout = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
    result.stderr = result.stderr.decode("utf-8", "replace").replace("\r\n", "\n")
    return result


def asmdbg(*args, env: dict | None = None, cwd: Path = REPO):
    return run([PYTHON, "-m", "asmdbg", *args], env, cwd)


def core(*args, env: dict | None = None, cwd: Path = REPO):
    return run([CORE, *args], env, cwd)


def tool(*args) -> str:
    result = run([TOOL, *args])
    assert result.returncode == 0, result.stderr
    return result.stdout


# ------------------------------------------------------------------ packages

def test_packages_match_python():
    expected = []
    for p in packages.PACKAGES.values():
        for field in ("title", "version", "url", "sha256", "size", "strip"):
            expected.append(f"{p.key}\t{field}\t{getattr(p, field)}")
        expected += [f"{p.key}\ttool\t{t}\t{path}" for t, path in p.tools.items()]
        expected += [f"{p.key}\tbin_dir\t{b}" for b in p.bin_dirs]
        for field in ("license", "license_url", "source_url"):
            expected.append(f"{p.key}\t{field}\t{getattr(p, field)}")
        expected += [f"{p.key}\tcomponent\t{c}" for c in p.components]
        expected += [f"{p.key}\texclude\t{e}" for e in p.exclude]
        expected += [f"{p.key}\tlicense_file\t{f}" for f in p.license_files]
    assert tool("packages").splitlines() == expected


def test_human_size_matches_python():
    rng = random.Random(8)
    sizes = [0, 1, 512, 1023, 1024, 1536, 2560, 1048575, 1048576, 1572864, 2621440,
             276414382, 56581138, 291570, 641314] + [rng.randrange(1 << 34) for _ in range(300)]
    assert tool("human", *map(str, sizes)).splitlines() == [packages.human(n) for n in sizes]


# ------------------------------------------------------------------ installing

@pytest.fixture
def http_folder(tmp_path: Path):
    """A local HTTP server for the files in tmp_path/www; yields (folder, base URL)."""
    www = tmp_path / "www"
    www.mkdir()
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(www))
    http.server.SimpleHTTPRequestHandler.log_message = lambda *args: None
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    yield www, f"http://127.0.0.1:{server.server_address[1]}/"
    server.shutdown()
    server.server_close()


def make_package(www: Path, base: str, key: str, files: dict[str, bytes], tools: dict[str, str],
                 **fields) -> Package:
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, data in files.items():
            archive.writestr(name, data)
    (www / f"{key}.zip").write_bytes(buffer.getvalue())
    values = dict(key=key, title=f"Title {key}", version="1.0", url=f"{base}{key}.zip",
                  sha256=hashlib.sha256(buffer.getvalue()).hexdigest(), size=1, strip="",
                  tools=tools, bin_dirs=("bin",), license="MIT", license_url="x", source_url="y")
    values.update(fields)
    return Package(**values)


def fake_packages(www: Path, base: str) -> dict[str, Package]:
    big = random.Random(3).randbytes(300_000)
    return {
        "mingw": make_package(www, base, "mingw",
                              {"mingw64/bin/gcc.exe": b"g" * 1000, "mingw64/bin/gdb.exe": big,
                               "mingw64/bin/cmake.exe": b"skip", "mingw64/share/doc/x": b"skip",
                               "mingw64/lib/": b"", "mingw64/lib/deep/x.a": b"lib"},
                              {"gcc": "bin/gcc.exe", "gdb": "bin/gdb.exe"}, strip="mingw64/",
                              exclude=("bin/cmake.exe", "share/doc/"),
                              license_files=("bin/gcc.exe", "missing.txt"),
                              components=("one - https://a", "two")),
        "cmake": make_package(www, base, "cmake", {"c/bin/cmake.exe": b"c"},
                              {"cmake": "bin/cmake.exe"}, strip="c/"),
        "ninja": make_package(www, base, "ninja", {"ninja.exe": b"n"}, {"ninja": "ninja.exe"},
                              bin_dirs=(".",)),
        "nasm": make_package(www, base, "nasm", {"nasm-9/nasm.exe": b"a"}, {"nasm": "nasm.exe"},
                             strip="nasm-9/", bin_dirs=(".",)),
    }


def spec_file(path: Path, catalog: dict[str, Package]) -> Path:
    path.write_text(json.dumps([{**p.__dict__, "tools": p.tools} for p in catalog.values()]),
                    encoding="utf-8")
    return path


def python_install(monkeypatch, catalog: dict[str, Package], root: Path, keys=None) -> str:
    monkeypatch.setattr(packages, "PACKAGES", catalog)
    try:
        return "installed:" + "".join(" " + k for k in packages.install(keys, root=root))
    except packages.ToolchainError as e:
        return f"error: {e}"


def c_install(spec: Path, root: Path, keys=()) -> str:
    lines = tool("install", str(root), str(spec), *keys).splitlines()
    return [line for line in lines if not line.startswith("progress: ")][-1]


def tree(root: Path) -> dict[str, bytes | None]:
    return {p.relative_to(root).as_posix(): (p.read_bytes() if p.is_file() else None)
            for p in sorted(root.rglob("*"))}


def test_install_matches_python(tmp_path, http_folder, monkeypatch):
    www, base = http_folder
    catalog = fake_packages(www, base)
    spec = spec_file(tmp_path / "spec.json", catalog)
    assert python_install(monkeypatch, catalog, tmp_path / "py") == \
        c_install(spec, tmp_path / "c") == "installed: mingw cmake ninja nasm"
    assert tree(tmp_path / "c") == tree(tmp_path / "py")
    assert not (tmp_path / "c" / "mingw-1.0" / "bin" / "cmake.exe").exists()
    assert (tmp_path / "c" / "licenses" / "mingw-gcc.exe").exists()
    # installed already: nothing to do, the licenses are written again
    assert c_install(spec, tmp_path / "c") == "installed:"
    progress = tool("install", str(tmp_path / "c2"), str(spec), "ninja", "mingw").splitlines()
    assert {line.split()[2] for line in progress if line.startswith("progress: ")} == \
        {"download", "extract", "done"}
    assert progress[-1] == "installed: ninja mingw"


def test_install_failures_match_python(tmp_path, http_folder, monkeypatch):
    www, base = http_folder
    catalog = fake_packages(www, base)
    cases = {
        "sha": Package(**{**catalog["ninja"].__dict__, "sha256": "0" * 64}),
        "slip": make_package(www, base, "evil", {"../../escape.exe": b"x", "ninja.exe": b"n"},
                             {"ninja": "ninja.exe"}),
        "missing": make_package(www, base, "miss", {"other.exe": b"x"}, {"ninja": "ninja.exe"}),
    }
    for name, broken in cases.items():
        broken = Package(**{**broken.__dict__, "key": "ninja"})
        bad = {**catalog, "ninja": broken}
        spec = spec_file(tmp_path / f"{name}.json", bad)
        expected = python_install(monkeypatch, bad, tmp_path / f"py-{name}", ["ninja"])
        actual = c_install(spec, tmp_path / f"c-{name}", ["ninja"])
        assert actual == expected and actual.startswith("error: "), name
        root = tmp_path / f"c-{name}"
        assert not (root / "ninja-1.0").exists() and not list(root.rglob("*.part"))
    assert not (tmp_path / "escape.exe").exists()
    unreachable = {**catalog, "ninja": Package(**{**catalog["ninja"].__dict__,
                                                  "url": base + "nao-existe.zip"})}
    actual = c_install(spec_file(tmp_path / "404.json", unreachable), tmp_path / "c-404", ["ninja"])
    assert actual == f"error: falha ao baixar {base}nao-existe.zip: HTTP Error 404"


# ------------------------------------------------------------------ language servers (C only)

def test_language_servers_list_and_install(tmp_path):
    """The Editor Mode's servers live in a folder of their own, installed like the tools."""
    env = {"ASMDBG_SERVERS_DIR": str(tmp_path / "s")}
    rows = json.loads(core("servers", "list", "--json", env=env).stdout)
    assert [r["key"] for r in rows] == ["clangd", "rust-analyzer", "lua-language-server", "taplo",
                                      "ruff", "neocmakelsp", "marksman", "node", "pyright",
                                      "typescript", "vscode-langservers", "intelephense",
                                      "bash-language-server", "yaml-language-server",
                                      "docker-langserver", "csharp-ls", "gopls"]
    assert all(r["path"] is None and r["size"] > 1_000_000 and r["license"] for r in rows)
    table = (REPO / "core/toolchain/language_servers.c").read_text(encoding="utf-8")
    sums = re.findall(r'\.sha256 = "([0-9a-f]{64})"', table)
    assert len(sums) == len([r for r in rows if "manager" not in r])
    # "installed" = the marker with the pinned SHA-256 and the program itself
    taplo = tmp_path / "s" / "taplo-0.10.0"
    taplo.mkdir(parents=True)
    (taplo / ".asmdbg-package.json").write_text(json.dumps({"sha256": sums[3]}), encoding="utf-8")
    assert json.loads(core("servers", "list", "--json", env=env).stdout)[3]["path"] is None
    (taplo / "taplo.exe").write_bytes(b"")
    assert json.loads(core("servers", "list", "--json", env=env).stdout)[3]["path"] == \
        str(taplo / "taplo.exe")
    assert "taplo.exe" in core("servers", "list", env=env).stdout
    done = core("servers", "install", "taplo", env=env)
    assert done.returncode == 0 and "nada (ja estava)" in done.stdout
    assert core("servers", "install", "nada", env=env).returncode == 2
    for args in ([], ["install"], ["list", "--x"], ["outro"]):
        wrong = core("servers", *args, env=env)
        assert wrong.returncode == 2 and "asmdbg servers install KEY" in wrong.stderr


def test_language_servers_from_package_managers(tmp_path):
    """npm runs on asmdbg's own Node.js, in its folder; C# and Go need the SDK on PATH."""
    folder = tmp_path / "s"
    env = {"ASMDBG_SERVERS_DIR": str(folder), "PATH": str(Path(os.environ["SYSTEMROOT"]) / "System32")}

    def rows() -> dict:
        return {r["key"]: r for r in json.loads(core("servers", "list", "--json", env=env).stdout)}

    before = rows()
    assert before["csharp-ls"]["needs"] == "SDK do .NET" and before["gopls"]["needs"] == "Go"
    refused = core("servers", "install", "gopls", env=env)
    assert refused.returncode == 2 and "https://go.dev/dl/" in refused.stderr
    assert not (folder / "gopls-0.25.0").exists()
    # an installed Node.js that cannot run, and then what the real npm leaves
    node = folder / f"node-{before['node']['version']}"
    npm = node / "node_modules" / "npm" / "bin"
    npm.mkdir(parents=True)
    table = (REPO / "core/toolchain/language_servers.c").read_text(encoding="utf-8")
    pinned = re.search(r'\.key = "node".*?\.sha256 = "(\w+)"', table, re.S).group(1)
    (node / ".asmdbg-package.json").write_text(json.dumps({"sha256": pinned}), encoding="utf-8")
    (node / "node.exe").write_bytes(b"")
    (npm / "npm-cli.js").write_text("", encoding="utf-8")
    assert rows()["pyright"]["size"] == before["pyright"]["size"] - before["node"]["size"]
    failed = core("servers", "install", "pyright", env=env)
    assert failed.returncode == 2 and rows()["pyright"]["path"] is None
    # the .cmd alone is not enough: an older version leaves it too
    package = node / "node_modules" / "pyright"
    package.mkdir()
    (node / "pyright-langserver.cmd").write_text("", encoding="utf-8")
    (package / "package.json").write_text('{"version": "1.0.0"}', encoding="utf-8")
    assert rows()["pyright"]["path"] is None
    (package / "package.json").write_text(
        json.dumps({"version": before["pyright"]["version"]}), encoding="utf-8")
    assert rows()["pyright"]["path"] == str(node / "pyright-langserver.cmd")
    assert "ja estava" in core("servers", "install", "pyright", env=env).stdout


def test_a_package_can_be_the_program_itself(tmp_path, http_folder):
    served, base = http_folder
    (served / "solo.exe").write_bytes(b"MZ solo")
    pack = Package("solo", "Solo", "1", base + "solo.exe",
                   hashlib.sha256(b"MZ solo").hexdigest(), 7, "", {"solo": "bin/solo.exe"},
                   (".",), "MIT", "https://x", "https://x")
    c_install(spec_file(tmp_path / "solo.json", {"solo": pack}), tmp_path / "c", ["solo"])
    assert (tmp_path / "c" / "solo-1" / "bin" / "solo.exe").read_bytes() == b"MZ solo"


# ------------------------------------------------------------------ status and build folder

def fake_toolchain(root: Path, keys=("mingw", "cmake", "ninja", "nasm"), extra=()) -> None:
    """The pinned packages 'installed' in root: markers with the pinned SHA-256, empty tools."""
    for key in keys:
        p = packages.PACKAGES[key]
        folder = packages.package_dir(p, root)
        for rel in [*p.tools.values(), *(extra if key == "mingw" else ())]:
            (folder / rel).parent.mkdir(parents=True, exist_ok=True)
            (folder / rel).write_bytes(b"")
        (folder / packages.MARKER).write_text(json.dumps({"sha256": p.sha256}), encoding="utf-8")


@pytest.mark.parametrize("keys", [(), ("mingw", "nasm"), ("mingw", "cmake", "ninja", "nasm")],
                         ids=["none", "some", "all"])
def test_status_matches_python(tmp_path, keys):
    root = tmp_path / "tool chain"
    fake_toolchain(root, keys)
    env = {"ASMDBG_TOOLCHAIN_DIR": str(root)}
    for args in (["tools", "status"], ["tools", "status", "--json"]):
        expected = asmdbg(*args, env=env)
        actual = core(*args, env=env)
        assert (actual.returncode, actual.stdout) == (expected.returncode, expected.stdout), args


def write_cache(folder: Path, **entries: str) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    lines = ["# comment", "//doc"] + [f"{k}:FILEPATH={v}" for k, v in entries.items()]
    (folder / "CMakeCache.txt").write_text("\n".join(lines), encoding="utf-8")
    (folder / "build.ninja").write_text("")     # without it the core counts it as not configured


def test_server_tools_status_matches_python(tmp_path, monkeypatch):
    root = tmp_path / "toolchain"
    fake_toolchain(root, extra=("bin/windres.exe", "bin/g++.exe"))
    monkeypatch.setenv("ASMDBG_TOOLCHAIN_DIR", str(root))
    mingw = packages.package_dir(packages.PACKAGES["mingw"], root) / "bin"
    gcc, windres = str(mingw / "gcc.exe").replace("\\", "/"), str(mingw / "windres.exe")
    ninja = str(packages.package_dir(packages.PACKAGES["ninja"], root) / "ninja.exe")
    nasm = str(packages.package_dir(packages.PACKAGES["nasm"], root) / "nasm.exe")
    projects = {name: tmp_path / name for name in
                ("empty", "plain", "ours", "other_ide", "release", "rc_ok", "rc_bad", "no_cmake")}
    for name, folder in projects.items():
        folder.mkdir()
        if name != "no_cmake":
            (folder / "CMakeLists.txt").write_text("project(x C)\n")
    write_cache(projects["ours"] / "cmake-build-debug", CMAKE_C_COMPILER=gcc,
                CMAKE_MAKE_PROGRAM=ninja, CMAKE_ASM_NASM_COMPILER=nasm)
    write_cache(projects["other_ide"] / "cmake-build-debug",
                CMAKE_C_COMPILER=r"C:\OutraIDE\gcc.exe", CMAKE_MAKE_PROGRAM=ninja)
    write_cache(projects["other_ide"] / "cmake-build-asmdbg", CMAKE_C_COMPILER=gcc.upper(),
                CMAKE_MAKE_PROGRAM=ninja)
    write_cache(projects["release"] / "cmake-build-release", CMAKE_C_COMPILER=gcc,
                CMAKE_MAKE_PROGRAM=ninja, CMAKE_BUILD_TYPE="Release")
    write_cache(projects["release"] / "cmake-build-debug", CMAKE_C_COMPILER=gcc,
                CMAKE_MAKE_PROGRAM=ninja, CMAKE_BUILD_TYPE="Release")
    write_cache(projects["rc_ok"] / "cmake-build-debug", CMAKE_C_COMPILER=gcc,
                CMAKE_MAKE_PROGRAM=ninja, CMAKE_RC_COMPILER=windres,
                CMAKE_USER_MAKE_RULES_OVERRIDE="C:/x/asmdbg-rules.cmake")
    write_cache(projects["rc_bad"] / "cmake-build-debug", CMAKE_C_COMPILER=gcc,
                CMAKE_MAKE_PROGRAM=ninja, CMAKE_RC_COMPILER=windres)
    requests = [{"id": 1, "cmd": "tools_status"}]
    for name, folder in projects.items():
        for build_type in ("Debug", "Release"):
            requests.append({"id": len(requests) + 1, "cmd": "tools_status",
                             "args": {"root": str(folder), "build_type": build_type}})
    compare(requests)
    fake_toolchain(root, ("mingw",))
    shutil.rmtree(packages.package_dir(packages.PACKAGES["ninja"], root))
    compare([{"id": 1, "cmd": "tools_status", "args": {"root": str(projects["ours"])}}])


# ------------------------------------------------------------------ real builds

PROJECT_FILES = {
    "CMakeLists.txt": "cmake_minimum_required(VERSION 3.20)\n"
                      "project(demo C ASM_NASM RC)\n"
                      "set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)\n"
                      "add_executable(demo main.c answer.asm res/app.rc)\n"
                      "target_include_directories(demo PRIVATE \"${CMAKE_SOURCE_DIR}/meu include\")\n",
    "main.c": "#include <stdio.h>\nint answer(void);\n"
              "int main(void) { printf(\"%d\\n\", answer()); return 0; }\n",
    "answer.asm": "section .text\nglobal answer\nanswer:\n    mov eax, 42\n    ret\n",
    "res/app.rc": "#include \"versao.h\"\n1 VERSIONINFO\nFILEVERSION VERSAO\nBEGIN\nEND\n",
    "meu include/versao.h": "#define VERSAO 1,2,3,4\n",
}


def make_project(folder: Path) -> Path:
    for name, text in PROJECT_FILES.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text, encoding="utf-8")
    return folder


def normalized_lines(text: str, root: Path) -> list[str]:
    forward = str(root).replace("\\", "/")
    lines = []
    for line in text.replace(str(root), "ROOT").replace(forward, "ROOT").splitlines():
        if "Build files have been written" in line or line.startswith("-- Configuring done") \
                or line.startswith("-- Generating done"):
            line = line.split("(")[0]
        lines.append(line)
    return lines


def test_cmake_build_matches_python(tmp_path):
    py_root = make_project(tmp_path / "py" / "meu projeto")
    c_root = make_project(tmp_path / "c" / "meu projeto")
    expected = asmdbg("tools", "build", py_root)
    actual = core("tools", "build", c_root)
    assert expected.returncode == 0, expected.stdout + expected.stderr
    assert actual.returncode == 0, actual.stdout + actual.stderr
    assert normalized_lines(actual.stdout, c_root) == normalized_lines(expected.stdout, py_root)
    exe = c_root / "cmake-build-debug" / "demo.exe"
    assert subprocess.run([str(exe)], capture_output=True, text=True,
                          env=dict(os.environ, PATH=str(TOOLCHAIN / "mingw-16.2.0-r3" / "bin"))
                          ).stdout.strip() == "42"
    rules = (c_root / "cmake-build-debug" / "asmdbg-rules.cmake").read_text()
    assert str(CORE).replace("\\", "/") + '\\" rcwrap <CMAKE_RC_COMPILER>' in rules
    # configured already: the second build only builds
    again = core("tools", "build", c_root)
    assert again.returncode == 0 and " -S " not in again.stdout
    # a folder whose .rc rule is the Python one is configured again by the C build
    switched = core("tools", "build", py_root, "--release")
    assert switched.returncode == 0 and "cmake-build-release" in switched.stdout
    from_python = core("tools", "build", py_root)
    assert from_python.returncode == 0, from_python.stdout
    assert " -S " in from_python.stdout.splitlines()[0]
    assert "rcwrap <CMAKE_RC_COMPILER>" in \
        (py_root / "cmake-build-debug" / "asmdbg-rules.cmake").read_text()


CACHED_SCRIPT = """cmake_minimum_required(VERSION 3.20)
project(demo C)
find_file(GERADOR gera.cmake PATHS "${CMAKE_SOURCE_DIR}/velho" "${CMAKE_SOURCE_DIR}/novo" NO_DEFAULT_PATH)
add_custom_command(OUTPUT valor.h COMMAND "${CMAKE_COMMAND}" -P "${GERADOR}")
add_executable(demo main.c "${CMAKE_CURRENT_BINARY_DIR}/valor.h")
target_include_directories(demo PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
"""


def script_project(root: Path) -> Path:
    """A project whose CMakeCache.txt keeps the path of the script that writes valor.h."""
    for name in ("velho", "novo"):
        (root / name).mkdir(parents=True)
        (root / name / "gera.cmake").write_text('file(WRITE valor.h "#define VALOR 0\\n")\n')
    (root / "CMakeLists.txt").write_text(CACHED_SCRIPT)
    (root / "main.c").write_text('#include "valor.h"\nint main(void) { return VALOR; }\n')
    return root


def test_clean_build_forgets_a_deleted_script(tmp_path):
    """CM1: `--clean-first` kept CMakeCache.txt, so the path of a script that no longer exists
    broke every "Limpar e compilar"."""
    root = script_project(tmp_path / "meu projeto")
    build = root / "cmake-build-debug"
    assert core("tools", "build", root).returncode == 0
    (build / "resto.txt").write_text("de um build antigo")
    shutil.rmtree(root / "velho")
    (build / "valor.h").unlink()
    assert core("tools", "build", root).returncode != 0      # the stale path is still in the cache
    clean = core("tools", "build", root, "--clean")
    assert clean.returncode == 0, clean.stdout + clean.stderr
    assert (build / "demo.exe").exists() and not (build / "resto.txt").exists()


def test_clean_build_deletes_only_its_own_folder(tmp_path):
    root = make_project(tmp_path / "projeto")
    build = root / "cmake-build-debug"
    assert core("tools", "build", root).returncode == 0
    others = [root / "cmake-build-release", root / "cmake-build-asmdbg", root / "build-timeflow"]
    assets = tmp_path / "assets"
    for folder in [*others, assets]:
        folder.mkdir()
        (folder / "guarde.txt").write_text("x")
    # a project may link its assets into the build folder: the link goes, the files stay
    subprocess.run(["cmd", "/c", "mklink", "/J", str(build / "assets"), str(assets)], check=True,
                   capture_output=True)
    # a program whose current folder is the build folder does not get in the way
    holder = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE, cwd=str(build))
    try:
        clean = core("tools", "build", root, "--clean")
    finally:
        holder.communicate(b"\n")
    assert clean.returncode == 0, clean.stdout + clean.stderr
    assert (build / "demo.exe").exists() and not (build / "assets").exists()
    assert all((folder / "guarde.txt").exists() for folder in [*others, assets])


def test_clean_build_leaves_the_folder_of_another_ide(tmp_path):
    root = make_project(tmp_path / "projeto")
    write_cache(root / "cmake-build-debug", CMAKE_C_COMPILER=r"C:\OutraIDE\gcc.exe")
    for _ in range(2):
        clean = core("tools", "build", root, "--clean")
        assert clean.returncode == 0, clean.stdout + clean.stderr
        assert (root / "cmake-build-asmdbg" / "demo.exe").exists()
    assert "OutraIDE" in (root / "cmake-build-debug" / "CMakeCache.txt").read_text()


def test_clean_build_names_the_file_in_use(tmp_path):
    root = make_project(tmp_path / "projeto")
    assert core("tools", "build", root).returncode == 0
    with open(root / "cmake-build-debug" / "demo.exe", "rb"):    # opened without FILE_SHARE_DELETE
        clean = core("tools", "build", root, "--clean")
    assert clean.returncode == 2
    assert "nao consegui apagar a pasta de build" in clean.stderr and "demo.exe" in clean.stderr


def test_build_after_a_failed_configure(tmp_path):
    """The failed configure leaves a CMakeCache.txt and no build.ninja: the next build has to
    configure again."""
    root = make_project(tmp_path / "projeto")
    lists = root / "CMakeLists.txt"
    good = lists.read_text(encoding="utf-8")
    lists.write_text(good + 'message(FATAL_ERROR "ainda nao")\n', encoding="utf-8")
    assert core("tools", "build", root, "--clean").returncode == 2
    assert (root / "cmake-build-debug" / "CMakeCache.txt").exists()
    lists.write_text(good, encoding="utf-8")
    again = core("tools", "build", root)
    assert again.returncode == 0, again.stdout + again.stderr


def test_clean_build_with_the_debugger_open(tmp_path):
    """The UI keeps the server (and its gdb, which has read the program) alive between a run
    and "Limpar e compilar"."""
    root = make_project(tmp_path / "projeto")
    assert core("tools", "build", root).returncode == 0
    server = subprocess.Popen([str(CORE), "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, env=dict(os.environ, ASMDBG_NEW_CONSOLE="0"))

    def call(number: int, command: str, **args) -> dict:
        server.stdin.write((json.dumps({"id": number, "cmd": command, "args": args}) + "\n").encode())
        server.stdin.flush()
        for raw in server.stdout:
            message = json.loads(raw)
            if message.get("id") == number:
                return message
        raise AssertionError("the server ended")

    try:
        assert call(1, "open", folder=str(root))["ok"]
        call(2, "break_set", file=str(root / "main.c"), line=3)
        assert call(3, "run")["result"]["reason"] == "breakpoint-hit"
        call(4, "kill")
        clean = core("tools", "build", root, "--clean")
        assert clean.returncode == 0, clean.stdout + clean.stderr
        assert call(5, "run")["result"]["reason"] == "breakpoint-hit"
        # run to the end: gdb still holds the program, until the "kill" the UI sends first
        assert call(6, "cont")["result"]["exited"]
        call(7, "kill")
        clean = core("tools", "build", root, "--clean")
        assert clean.returncode == 0, clean.stdout + clean.stderr
    finally:
        server.kill()
        server.wait()


def test_dos_clean_deletes_what_the_build_writes(tmp_path):
    root = dos_projects(tmp_path)["exe"]
    assert core("tools", "build", root).returncode == 0
    (root / "bin" / "obj" / "guarde.obj").write_text("do usuario")
    (root / "main.asm").write_text("erro de sintaxe aqui,\n")
    assert core("tools", "build", root, "--clean").returncode == 1
    left = sorted(p.name for p in (root / "bin").rglob("*") if p.is_file())
    assert left == ["guarde.obj"]


def test_cmake_errors_match_python(tmp_path):
    empty = tmp_path / "vazio"
    empty.mkdir()
    for args in (["tools", "build", empty], ["tools", "configure", empty, "--release"],
                 ["tools", "install", "--only", "nada"], ["tools", "status", "--x"]):
        expected = asmdbg(*args)
        actual = core(*args)
        assert actual.returncode == expected.returncode, args
        if expected.returncode != 2 or "nada" not in args and "--x" not in args:
            assert actual.stderr == expected.stderr, args


def test_rc_wrap_matches_python(tmp_path):
    folder = tmp_path / "com espaco"
    make_project(folder)
    windres = TOOLCHAIN / "mingw-16.2.0-r3" / "bin" / "windres.exe"
    script = REPO / "asmdbg" / "toolchain" / "rcwrap.py"
    env = {"PATH": str(windres.parent) + os.pathsep + os.environ["PATH"]}
    outputs = {}
    for kind, argv in (("py", [PYTHON, script]), ("c", [CORE, "rcwrap"])):
        obj = tmp_path / f"saida {kind}.obj"
        result = run([*argv, windres, "-O", "coff", "-DX=1", "-I", folder / "meu include",
                      folder / "res" / "app.rc", obj], env)
        assert result.returncode == 0, result.stdout + result.stderr
        outputs[kind] = obj.read_bytes()
    assert outputs["c"] == outputs["py"]
    plain = run([CORE, "rcwrap", windres, "--version"], env)
    assert plain.returncode == 0 and "windres" in plain.stdout
    assert run([CORE, "rcwrap"]).returncode == 2


DOS_COM = "org 100h\n%include \"defs.inc\"\n    mov ah, 4Ch\n    mov al, CODIGO\n    int 21h\n"
DOS_EXE_MAIN = ("segment code\n..start:\n    mov ax, data\n    mov ds, ax\n    extern sai\n"
                "    call far sai\nsegment data\n    db 1\nsegment stack stack\n    resb 64\n")
DOS_EXE_SUB = "segment code2\nglobal sai\nsai:\n    mov ax, 4C00h\n    int 21h\n"


def dos_projects(base: Path) -> dict[str, Path]:
    com = base / "com"
    (com / "inc").mkdir(parents=True)
    (com / "inc" / "defs.inc").write_text("CODIGO equ 3\n")
    (com / "prog.asm").write_text(DOS_COM)
    (com / "asmdbg.toml").write_text('target = "com"\nsources = ["prog.asm"]\n'
                                     'include_dirs = ["inc"]\ndefines = ["X=1"]\n')
    exe = base / "exe"
    exe.mkdir()
    (exe / "main.asm").write_text(DOS_EXE_MAIN)
    (exe / "sai.asm").write_text(DOS_EXE_SUB)
    (exe / "asmdbg.toml").write_text('target = "exe"\nsources = ["main.asm", "sai.asm"]\n'
                                     'output = "bin/jogo.exe"\n')
    broken = base / "broken"
    broken.mkdir()
    (broken / "prog.asm").write_text("org 100h\n    mov ax, \n")
    (broken / "asmdbg.toml").write_text('target = "com"\nsources = ["prog.asm"]\n')
    return {"com": com, "exe": exe, "broken": broken}


def test_dos_build_matches_python(tmp_path):
    expected_projects = dos_projects(tmp_path / "py")
    actual_projects = dos_projects(tmp_path / "c")
    for name in expected_projects:
        for args in (["tools", "build"], ["tools", "build", "--clean"], ["tools", "configure"]):
            expected = asmdbg(*args, expected_projects[name])
            actual = core(*args, actual_projects[name])
            assert actual.returncode == expected.returncode, (name, args, actual.stdout)
            assert normalized_lines(actual.stdout, actual_projects[name]) == \
                normalized_lines(expected.stdout, expected_projects[name]), (name, args)
    assert tree(actual_projects["com"] / "build") == tree(expected_projects["com"] / "build")
    # the objects hold their own folder's path; the C linker ends the .map lines with \n
    for name in ("jogo.exe", "jogo.map"):
        assert (actual_projects["exe"] / "bin" / name).read_bytes() == \
            (expected_projects["exe"] / "bin" / name).read_bytes().replace(b"\r\n", b"\n")


def test_dos_project_output_matches_python(tmp_path):
    projects = dos_projects(tmp_path)
    compare([{"id": 1, "cmd": "open", "args": {"config": str(projects["com"] / "asmdbg.toml")}},
             {"id": 2, "cmd": "open", "args": {"config": str(projects["exe"] / "asmdbg.toml")}}])
