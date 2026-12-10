"""Conjunto de ferramentas em uso: as do proprio asmdbg (pacotes baixados uma vez, versao e SHA256
fixos). Nada vem do PATH nem de outra IDE: assim o build nao muda conforme o que estiver instalado
na maquina.
"""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.toolchain.packages import PACKAGES, is_installed, package_dir, toolchain_dir

TOOLS = ("gcc", "gdb", "cmake", "ninja", "nasm")


@dataclass
class Toolset:
    tools: dict[str, Path | None]
    package: dict[str, str]                # ferramenta -> pacote do asmdbg que a fornece
    bin_dirs: list[Path] = field(default_factory=list)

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
            rows.append({"tool": t, "path": self.get(t),
                         "package": pkg.key if pkg else None,
                         "version": pkg.version if pkg else None,
                         "size": pkg.size if pkg else None})
        return {"ready": self.ready, "missing": self.missing,
                "missing_packages": self.missing_packages,
                "download_size": sum(PACKAGES[k].size for k in self.missing_packages),
                "toolchain_dir": str(toolchain_dir()), "bin_dirs": [str(d) for d in self.bin_dirs], "tools": rows}


def _own_package_for(tool: str) -> str:
    return next(k for k, p in PACKAGES.items() if tool in p.tools)


def resolve() -> Toolset:
    tools: dict[str, Path | None] = {}
    package: dict[str, str] = {}
    bins: list[Path] = []
    for t in TOOLS:
        key = _own_package_for(t)
        pkg = PACKAGES[key]
        package[t] = key
        if is_installed(pkg):
            d = package_dir(pkg)
            tools[t] = d / pkg.tools[t]
            for b in pkg.bin_dirs:
                if (d / b).resolve() not in [x.resolve() for x in bins]:
                    bins.append(d / b)
        else:
            tools[t] = None
    return Toolset(tools, package, bins)
