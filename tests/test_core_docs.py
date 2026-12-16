"""C core, phase C7a: the documentation's pinned sources, downloads and zip archives.

The C code (core/docs, base/http, base/sha256) is compared with what the Python version
uses: asmdbg/docs/sources.py for the pinned table and the download rules, zlib for DEFLATE
and zipfile for archives, through core/tests/docs_tool. Downloads go to a local HTTP server,
so the test needs no network; the real archives already downloaded (asmdbg docs build) are
read too when present.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import functools
import hashlib
import http.server
import io
import random
import subprocess
import threading
import zipfile
import zlib
from pathlib import Path

import pytest

from asmdbg.docs import sources
from tests.conftest import _real_archive
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 - builds core/

DOCS_TOOL = BUILD / "tests" / "docs_tool.exe"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")


def docs_tool(*args: str) -> str:
    result = subprocess.run([str(DOCS_TOOL), *args], capture_output=True)
    assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
    return result.stdout.decode("utf-8").replace("\r\n", "\n")


# ------------------------------------------------------------------ pinned sources

def test_sources_match_python():
    expected = []
    for s in sources.SOURCES.values():
        for field in ("key", "title", "version", "url", "sha256", "filename", "license",
                      "license_url", "homepage", "attribution"):
            expected.append(f"{s.key}\t{field}\t{getattr(s, field)}")
        expected += [f"{s.key}\tfile\t{base}\t{path}\t{sha}" for base, path, sha in s.files]
    assert docs_tool("sources").splitlines() == expected


# ------------------------------------------------------------------ DEFLATE

def payloads() -> dict[str, bytes]:
    rng = random.Random(715)
    text = "".join(f"line {i}: {rng.choice(['mov', 'push', 'call', 'ret'])} rax, {i * 7}\n"
                   for i in range(20000)).encode()
    return {
        "empty": b"",
        "one_byte": b"x",
        "random": rng.randbytes(200_000),
        "zeros": bytes(300_000),
        "text": text,
        "mixed": b"".join(rng.randbytes(rng.randrange(1, 300)) * rng.randrange(1, 40)
                          for _ in range(2000)),
    }


STREAMS = [(level, strategy, wbits) for level in (0, 1, 6, 9)
           for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FIXED, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE)
           for wbits in (-15, -9)]


@pytest.mark.parametrize("name", list(payloads()))
def test_inflate_matches_zlib(tmp_path: Path, name: str):
    data = payloads()[name]
    expected = hashlib.sha256(data).hexdigest()
    for level, strategy, wbits in STREAMS:
        compressor = zlib.compressobj(level, zlib.DEFLATED, wbits, 9, strategy)
        raw = tmp_path / "stream.raw"
        raw.write_bytes(compressor.compress(data) + compressor.flush())
        got = docs_tool("inflate", str(raw), str(len(data))).strip()
        assert got == expected, (level, strategy, wbits)


def test_damaged_streams_fail_cleanly(tmp_path: Path):
    data = payloads()["text"]
    compressor = zlib.compressobj(9, zlib.DEFLATED, -15)
    stream = compressor.compress(data) + compressor.flush()
    rng = random.Random(1)
    raw = tmp_path / "stream.raw"
    for cut in (1, 10, len(stream) // 2, len(stream) - 1):
        raw.write_bytes(stream[:cut])
        assert docs_tool("inflate", str(raw), str(len(data))).startswith("error: ")
    for _ in range(30):
        damaged = bytearray(stream)
        damaged[rng.randrange(len(damaged))] ^= 1 << rng.randrange(8)
        raw.write_bytes(bytes(damaged))
        out = docs_tool("inflate", str(raw), str(len(data))).strip()
        # A flipped bit may still decode to bytes of the right size; then they differ.
        assert out.startswith("error: ") or out != hashlib.sha256(data).hexdigest()


# ------------------------------------------------------------------ zip

def zipfile_listing(path: Path) -> str:
    with zipfile.ZipFile(path) as z:
        return "".join(f"{i.filename}\t{i.file_size}\t{hashlib.sha256(z.read(i)).hexdigest()}\n"
                       for i in z.infolist())


def make_archive(path: Path) -> None:
    rng = random.Random(3)
    data = payloads()
    with zipfile.ZipFile(path, "w") as z:
        z.comment = b"archive comment " * 100
        z.writestr("folder/", b"")
        for level in (0, 1, 9):
            for name, payload in data.items():
                z.writestr(f"folder/{name}-{level}.bin", payload,
                           compress_type=zipfile.ZIP_DEFLATED, compresslevel=level)
        z.writestr("stored.txt", data["text"][:5000], compress_type=zipfile.ZIP_STORED)
        z.writestr("acentuação/ü.txt", "não ASCII".encode())
    # Entries written to a stream that cannot seek carry a data descriptor (sizes after the data).
    buffer = io.BytesIO()

    class Unseekable(io.RawIOBase):
        def writable(self):
            return True

        def write(self, b):
            return buffer.write(b)

    with zipfile.ZipFile(Unseekable(), "w", zipfile.ZIP_DEFLATED) as z:
        for i in range(5):
            with z.open(f"streamed{i}.bin", "w") as f:
                f.write(rng.randbytes(1000) * (i + 1))
    path.with_suffix(".streamed.zip").write_bytes(buffer.getvalue())


def test_zip_matches_zipfile(tmp_path: Path):
    archive = tmp_path / "made.zip"
    make_archive(archive)
    for path in (archive, archive.with_suffix(".streamed.zip")):
        assert docs_tool("zip", str(path)) == zipfile_listing(path), path.name


REAL_ZIPS = [("nasm", None), ("c", None), ("sdl", None)] + [("rbil", part) for part in
                                                ("inter61a.zip", "inter61b.zip", "inter61c.zip",
                                                 "inter61d.zip")]


@pytest.mark.parametrize("key,part", REAL_ZIPS, ids=lambda v: v or "")
def test_real_archives_match_zipfile(key: str, part: str | None):
    found = _real_archive(sources.SOURCES[key])
    if found is None:
        pytest.skip(f"{key} not downloaded (asmdbg docs build)")
    path = found / part if part else found
    assert docs_tool("zip", str(path)) == zipfile_listing(path)


def test_damaged_zip_fails_cleanly(tmp_path: Path):
    archive = tmp_path / "made.zip"
    make_archive(archive)
    good = archive.read_bytes()
    damaged = tmp_path / "damaged.zip"
    damaged.write_bytes(good[: len(good) // 2])
    assert docs_tool("zip", str(damaged)).startswith("error: not a zip archive")
    changed = bytearray(good)
    changed[good.index(b"line 0:", good.index(b"stored.txt")) + 2] ^= 0x20   # stored entry
    damaged.write_bytes(bytes(changed))
    assert "error: stored.txt: CRC-32 does not match" in docs_tool("zip", str(damaged))


# ------------------------------------------------------------------ fetch

@pytest.fixture
def http_folder(tmp_path: Path):
    """A local HTTP server for the files in tmp_path/www; yields (folder, base URL)."""
    www = tmp_path / "www"
    www.mkdir()
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(www))
    http.server.SimpleHTTPRequestHandler.log_message = lambda *args: None
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    yield www, f"http://127.0.0.1:{server.server_address[1]}/"
    server.shutdown()
    server.server_close()


def python_fetch(folder: Path, name: str, url: str, sha: str, offline: bool) -> list[str]:
    lines: list[str] = []
    src = sources.Source(key="x", title="X", version="1", url=url, sha256=sha, filename=name,
                         license="", license_url="", homepage="", attribution="")
    try:
        path = sources.fetch(src, folder, offline=offline,
                             progress=lambda message: lines.append(f"progress: {message}"))
        lines.append(f"ok: {path}")
    except sources.SourceError as e:
        lines.append(f"error: {e}")
    return lines


def c_fetch(folder: Path, name: str, url: str, sha: str, offline: bool) -> list[str]:
    args = ["fetch", str(folder), name, url, sha] + (["--offline"] if offline else [])
    return docs_tool(*args).splitlines()


def test_fetch_matches_python(tmp_path: Path, http_folder):
    www, base = http_folder
    payload = random.Random(9).randbytes(300_000)
    (www / "a.zip").write_bytes(payload)
    sha = hashlib.sha256(payload).hexdigest()
    wrong = "0" * 64
    steps = [
        ("offline before downloading", sha, True),
        ("download", sha, False),
        ("already there, offline", sha, True),
        ("already there, online: no download", sha, False),
        ("pinned hash differs, offline", wrong, True),
        ("pinned hash differs, online", wrong, False),
    ]
    results = {}
    for kind, run in (("py", python_fetch), ("c", c_fetch)):
        folder = tmp_path / kind
        results[kind] = [run(folder, "a.zip", base + "a.zip", pin, offline)
                         for _, pin, offline in steps]
        assert (folder / "a.zip").read_bytes() == payload
        assert not (folder / "a.zip.part").exists()
    for (label, *_), want, got in zip(steps, results["py"], results["c"]):
        assert got == [line.replace(str(tmp_path / "py"), str(tmp_path / "c")) for line in want], label


def test_fetch_failures_match_python(tmp_path: Path, http_folder):
    _www, base = http_folder
    url = base + "missing.zip"
    want = python_fetch(tmp_path / "py", "missing.zip", url, "0" * 64, False)
    got = c_fetch(tmp_path / "c", "missing.zip", url, "0" * 64, False)
    # urllib adds the server's reason phrase; WinHTTP is asked only for the status code.
    assert want == [f"progress: baixando {url}",
                    f"error: falha ao baixar {url}: HTTP Error 404: File not found"]
    assert got == [f"progress: baixando {url}", f"error: falha ao baixar {url}: HTTP Error 404"]
    assert not (tmp_path / "c" / "missing.zip.part").exists()


def test_sha256_file(tmp_path: Path):
    path = tmp_path / "data.bin"
    data = random.Random(4).randbytes(1_000_003)
    path.write_bytes(data)
    assert docs_tool("sha256", str(path)).strip() == hashlib.sha256(data).hexdigest()
