"""Conjunto de ferramentas em uso: o proprio do asmdbg ou o do CLion (provedor unico, sem misturar).

O provedor escolhido fica em <toolchain>/settings.json. Com o CLion, gcc/gdb/cmake/ninja vem da
instalacao dele e o NASM do pacote do asmdbg (o CLion nao traz NASM). Nada vem do PATH: assim o
build nao muda conforme o que estiver instalado na maquina.
"""

from __future__ import annotations

import glob
import json
import os
import re
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.toolchain.packages import PACKAGES, is_installed, package_dir, toolchain_dir

TOOLS = ("gcc", "gdb", "cmake", "ninja", "nasm")
PROVIDERS = ("asmdbg", "clion")

# caminhos dentro de uma instalacao do CLion
CLION_TOOLS = {
    "gcc": "bin/mingw/bin/gcc.exe",
    "gdb": "bin/gdb/win/x64/bin/gdb.exe",
    "cmake": "bin/cmake/win/x64/bin/cmake.exe",
    "ninja": "bin/ninja/win/x64/ninja.exe",
}
CLION_BIN_DIRS = ("bin/mingw/bin",)


def _settings_path() -> Path:
    return toolchain_dir() / "settings.json"


def get_provider() -> str:
    try:
        p = json.loads(_settings_path().read_text(encoding="utf-8")).get("provider")
    except (OSError, ValueError):
        p = None
    return p if p in PROVIDERS else "asmdbg"


def set_provider(provider: str) -> None:
    if provider not in PROVIDERS:
        raise ValueError(f"provedor desconhecido: {provider} (use {' ou '.join(PROVIDERS)})")
    if provider == "clion" and find_clion() is None:
        raise ValueError("CLion nao encontrado: so da para usar as ferramentas do asmdbg")
    path = _settings_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        data = {}
    data["provider"] = provider
    path.write_text(json.dumps(data, indent=1), encoding="utf-8")


def _version_key(path: str) -> tuple:
    return tuple(int(x) for x in re.findall(r"\d+", Path(path).name)) or (0,)


def find_clion() -> Path | None:
    """Pasta da instalacao do CLion mais nova que tenha o MinGW embutido (ASMDBG_CLION_HOME manda;
    vazio = sem CLion)."""
    env = os.environ.get("ASMDBG_CLION_HOME")
    if env is not None:
        return Path(env) if env and (Path(env) / CLION_TOOLS["gcc"]).is_file() else None
    pats = [os.path.join(os.environ.get(v, ""), "JetBrains", "CLion*") for v in ("ProgramFiles", "ProgramW6432")]
    local = os.environ.get("LOCALAPPDATA", "")
    if local:
        pats += [os.path.join(local, "Programs", "CLion*"),
                 os.path.join(local, "JetBrains", "Toolbox", "apps", "CLion", "*", "*")]
    hits = {h for pat in pats if pat.strip(os.sep) for h in glob.glob(pat)}
    hits = [h for h in hits if (Path(h) / CLION_TOOLS["gcc"]).is_file()]
    if not hits:
        return None
    return Path(sorted(hits, key=_version_key)[-1])


@dataclass
class Toolset:
    provider: str
    tools: dict[str, Path | None]
    source: dict[str, str]                 # ferramenta -> "asmdbg" | "clion"
    package: dict[str, str]                # ferramenta -> pacote do asmdbg que a fornece (se for o caso)
    bin_dirs: list[Path] = field(default_factory=list)
    clion: Path | None = None

    @property
    def missing(self) -> list[str]:
        return [t for t in TOOLS if self.tools.get(t) is None]

    @property
    def missing_packages(self) -> list[str]:
        return list(dict.fromkeys(self.package[t] for t in self.missing if t in self.package))

    @property
    def ready(self) -> bool:
        return not self.missing

    def get(self, tool: str) -> str | None:
        p = self.tools.get(tool)
        return str(p) if p else None

    def env(self, base: dict | None = None) -> dict:
        """Ambiente com as pastas do toolchain na frente do PATH (as/ld do gcc, dlls do gdb e do programa)."""
        env = dict(os.environ if base is None else base)
        key = next((k for k in env if k.upper() == "PATH"), "PATH")
        dirs = [str(d) for d in self.bin_dirs]
        rest = [p for p in env.get(key, "").split(os.pathsep) if p and p not in dirs]
        env[key] = os.pathsep.join(dirs + rest)
        return env

    def as_dict(self) -> dict:
        rows = []
        for t in TOOLS:
            pkg = PACKAGES.get(self.package.get(t, ""))
            rows.append({"tool": t, "path": self.get(t), "source": self.source.get(t),
                         "package": pkg.key if pkg else None,
                         "version": pkg.version if pkg and self.source.get(t) == "asmdbg" else None,
                         "size": pkg.size if pkg else None})
        return {"provider": self.provider, "ready": self.ready, "missing": self.missing,
                "missing_packages": self.missing_packages,
                "download_size": sum(PACKAGES[k].size for k in self.missing_packages),
                "clion": str(self.clion) if self.clion else None,
                "toolchain_dir": str(toolchain_dir()), "bin_dirs": [str(d) for d in self.bin_dirs], "tools": rows}


def _own_package_for(tool: str) -> str:
    return next(k for k, p in PACKAGES.items() if tool in p.tools)


def resolve(provider: str | None = None) -> Toolset:
    provider = provider or get_provider()
    clion = find_clion()
    if provider == "clion" and clion is None:
        provider = "asmdbg"
    tools: dict[str, Path | None] = {}
    source: dict[str, str] = {}
    package: dict[str, str] = {}
    bins: list[Path] = []
    for t in TOOLS:
        if provider == "clion" and t in CLION_TOOLS:
            p = clion / CLION_TOOLS[t]
            tools[t] = p if p.is_file() else None
            source[t] = "clion"
            continue
        key = _own_package_for(t)
        pkg = PACKAGES[key]
        package[t] = key
        source[t] = "asmdbg"
        if is_installed(pkg):
            d = package_dir(pkg)
            tools[t] = d / pkg.tools[t]
            for b in pkg.bin_dirs:
                if (d / b).resolve() not in [x.resolve() for x in bins]:
                    bins.append(d / b)
        else:
            tools[t] = None
    if provider == "clion":
        bins = [clion / b for b in CLION_BIN_DIRS] + [clion / Path(CLION_TOOLS[t]).parent for t in ("cmake", "ninja")] + bins
    return Toolset(provider, tools, source, package, bins, clion)
