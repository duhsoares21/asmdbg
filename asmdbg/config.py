"""Configuracao por projeto (asmdbg.toml)."""

from __future__ import annotations

import tomllib
from dataclasses import dataclass, field
from pathlib import Path

ABIS = ("sysv", "win64")
TARGETS = ("", "com", "exe")   # "" = x86-64 (padrao); "com" = DOS .COM; "exe" = DOS .EXE (MZ), 16 bits

# Supressoes feitas pela UI (Achados > clique direito), no mesmo formato do [suppress] do asmdbg.toml.
SUPPRESS_FILE = ".asmdbg/suppress.toml"


def _ids(value) -> list[str]:
    return [s.strip() for s in str(value).split(",") if s.strip()]


def merge_suppress(*tables: dict[str, str]) -> dict[str, str]:
    """Une tabelas [suppress]; a mesma chave junta os IDs (sem repetir)."""
    out: dict[str, list[str]] = {}
    for table in tables:
        for key, ids in table.items():
            cur = out.setdefault(key, [])
            cur += [i for i in _ids(ids) if i not in cur]
    return {k: ",".join(v) for k, v in out.items() if v}


def read_local_suppress(root: Path) -> dict[str, str]:
    p = Path(root) / SUPPRESS_FILE
    if not p.is_file():
        return {}
    with p.open("rb") as f:
        return {str(k): str(v) for k, v in tomllib.load(f).get("suppress", {}).items()}


def _toml_str(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_local_suppress(root: Path, table: dict[str, str]) -> Path:
    p = Path(root) / SUPPRESS_FILE
    p.parent.mkdir(parents=True, exist_ok=True)
    lines = ["# Supressoes feitas pelo asmdbg (Achados > clique direito > Suprimir).",
             "# Mesmo formato do [suppress] do asmdbg.toml: \"arquivo:alvo\" = \"ID[,ID]\".", "", "[suppress]"]
    lines += [f"{_toml_str(k)} = {_toml_str(v)}" for k, v in sorted(table.items())]
    p.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return p


# Argumentos e pasta de trabalho do programa editados pela UI (E3); valem por cima dos do asmdbg.toml.
RUN_FILE = ".asmdbg/run.toml"


def read_local_run(root: Path) -> dict:
    p = Path(root) / RUN_FILE
    if not p.is_file():
        return {}
    with p.open("rb") as f:
        data = tomllib.load(f)
    out: dict = {}
    if isinstance(data.get("args"), list):
        out["args"] = [str(a) for a in data["args"]]
    if isinstance(data.get("workdir"), str):
        out["workdir"] = data["workdir"]
    if data.get("build_type") in ("Debug", "Release"):
        out["build_type"] = data["build_type"]
    return out


def write_local_run(root: Path, args: list[str], workdir: str | None, build_type: str | None = None) -> Path:
    p = Path(root) / RUN_FILE
    p.parent.mkdir(parents=True, exist_ok=True)
    lines = ["# Execucao do programa pela UI do asmdbg (argumentos e pasta de trabalho).",
             "# Vale por cima de args/workdir do asmdbg.toml; workdir relativo a raiz do projeto.",
             "args = [" + ", ".join(_toml_str(a) for a in args) + "]"]
    if workdir:
        lines.append(f"workdir = {_toml_str(workdir)}")
    if build_type and build_type != "Debug":
        lines.append(f"build_type = {_toml_str(build_type)}  # Debug | Release (pasta de build por configuracao)")
    p.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return p


@dataclass(frozen=True)
class AbiRule:
    match: str  # padrao fnmatch sobre o nome do simbolo chamado
    abi: str


@dataclass
class ProjectConfig:
    root: Path
    # Fontes: via compile_commands.json (build_dir) ou lista explicita (sources).
    build_dir: Path | None = None
    sources: list[Path] = field(default_factory=list)
    defines: list[str] = field(default_factory=list)
    include_dirs: list[Path] = field(default_factory=list)
    entry_points: list[str] = field(default_factory=lambda: ["main"])
    default_abi: str = "sysv"  # ABI de calls externos sem regra
    internal_abi: str = "sysv"  # convencao das funcoes asm do proprio projeto
    abi_rules: list[AbiRule] = field(default_factory=list)
    c_sources: list[Path] = field(default_factory=list)
    c_include_dirs: list[Path] = field(default_factory=list)
    known_externs: list[str] = field(default_factory=list)
    types: dict[str, str] = field(default_factory=dict)  # simbolo -> tipo C do conteudo
    suppress: dict[str, str] = field(default_factory=dict)  # efetiva: asmdbg.toml + SUPPRESS_FILE
    suppress_config: dict[str, str] = field(default_factory=dict)  # so a do asmdbg.toml (somente leitura na UI)
    suppress_local: dict[str, str] = field(default_factory=dict)  # so a do SUPPRESS_FILE (editada pela UI)
    # Formato de saida do NASM (-f) para fontes sem compile_commands; None = deduz de default_abi.
    format: str | None = None
    nasm: str | None = None  # executavel do NASM; None = o do compile_commands ou o do PATH
    # Flags de montagem do build real (ex.: ["-g", "-Fcv8"]), somadas as do compile_commands.
    # O BLD001 monta cada unidade com elas: so -f/-D/-I nao reproduz falhas da geracao de debug.
    nasm_flags: list[str] = field(default_factory=list)
    cwd: Path | None = None  # diretorio de trabalho do NASM para 'sources' (padrao: root)
    program: Path | None = None  # executavel para depurar (asmdbg run/ui)
    args: list[str] = field(default_factory=list)  # argumentos do programa (E3)
    workdir: Path | None = None  # pasta de trabalho do programa (padrao: a do executavel)
    build_type: str = "Debug"  # Debug | Release (E6): pasta de build e CMAKE_BUILD_TYPE
    # "exe" = programa DOS .EXE (X7): cada fonte com -f obj e o linker OMF do asmdbg (asmdbg/dos/omf.py).
    # "com" = programa DOS .COM (16 bits): o build so monta sources[0] com -f bin em 'output'; nao
    # executa/depura e a analise so roda as regras independentes de arquitetura. "" = x86-64.
    target: str = ""
    output: Path | None = None

    @property
    def is_com(self) -> bool:
        return self.target == "com"

    @property
    def is_exe(self) -> bool:
        """DOS .EXE (X7): cada fonte vira um objeto OMF (nasm -f obj) e o linker do asmdbg gera o MZ."""
        return self.target == "exe"

    @property
    def is_dos(self) -> bool:
        """Programa DOS de 16 bits (.COM ou .EXE): emulador 8086 do asmdbg e regras de DOS."""
        return self.target in ("com", "exe")

    @property
    def nasm_format(self) -> str:
        if self.format:
            return self.format
        if self.is_com:
            return "bin"
        if self.is_exe:
            return "obj"
        return "win64" if self.default_abi == "win64" else "elf64"

    @classmethod
    def from_dict(cls, data: dict, root: Path) -> "ProjectConfig":
        root = Path(root)

        def paths(key: str) -> list[Path]:
            out: list[Path] = []
            for p in data.get(key, []):
                if any(ch in str(p) for ch in "*?["):  # padrao glob relativo a raiz
                    out += sorted(q.resolve() for q in root.glob(str(p)))
                else:
                    out.append((root / p).resolve())
            return out

        rules = [AbiRule(r["match"], r["abi"]) for r in data.get("abi_rule", [])]
        for abi in [data.get("default_abi", "sysv"), data.get("internal_abi", "sysv"), *(r.abi for r in rules)]:
            if abi not in ABIS:
                raise ValueError(f"ABI desconhecida: {abi!r} (use {ABIS})")
        target = str(data.get("target", ""))
        if target not in TARGETS:
            raise ValueError(f"target desconhecido: {target!r} (use {' ou '.join(repr(t) for t in TARGETS)})")
        build_dir = data.get("build_dir")
        sup_config = {str(k): str(v) for k, v in data.get("suppress", {}).items()}
        sup_local = read_local_suppress(root)
        local_run = read_local_run(root)
        return cls(
            root=root.resolve(),
            build_dir=(root / build_dir).resolve() if build_dir else None,
            sources=paths("sources"),
            defines=list(data.get("defines", [])),
            include_dirs=paths("include_dirs"),
            entry_points=list(data.get("entry_points", ["main"])),
            default_abi=data.get("default_abi", "sysv"),
            internal_abi=data.get("internal_abi", "sysv"),
            abi_rules=rules,
            c_sources=paths("c_sources"),
            c_include_dirs=paths("c_include_dirs"),
            known_externs=list(data.get("known_externs", [])),
            types=dict(data.get("types", {})),
            suppress=merge_suppress(sup_config, sup_local),
            suppress_config=sup_config,
            suppress_local=sup_local,
            format=data.get("format"),
            nasm=data.get("nasm"),
            nasm_flags=[str(f) for f in data.get("nasm_flags", [])],
            cwd=(root / data["cwd"]).resolve() if data.get("cwd") else None,
            program=(root / data["program"]).resolve() if data.get("program") else None,
            args=[str(a) for a in (local_run["args"] if "args" in local_run else data.get("args", []))],
            workdir=(root / wd).resolve() if (wd := local_run.get("workdir", data.get("workdir"))) else None,
            build_type=local_run.get("build_type", data.get("build_type", "Debug")),
            target=target,
            output=(root / data["output"]).resolve() if data.get("output") else None,
        )

    @classmethod
    def load(cls, path: Path, root: Path | None = None) -> "ProjectConfig":
        """Le o asmdbg.toml; caminhos relativos a 'root' (padrao: pasta do arquivo)."""
        path = Path(path)
        with path.open("rb") as f:
            return cls.from_dict(tomllib.load(f), Path(root) if root is not None else path.parent)
