"""Modelo de achado (contrato entre analisador, relatorios e testes)."""

from __future__ import annotations

from dataclasses import dataclass, field

from asmdbg.catalog import RULES, Severity


@dataclass(frozen=True)
class Location:
    file: str  # caminho relativo a raiz do projeto, com '/'
    line: int  # 1-based, no arquivo-fonte original (nao no nasm -E)


@dataclass
class Finding:
    id: str
    location: Location
    message: str
    function: str | None = None
    # Locais relacionados (ex.: o call que compensa, a instrucao que definiu o valor).
    related: list[Location] = field(default_factory=list)
    # STK001/STK002: cadeia de funcoes desde o entry point ate o destino do call.
    chain: list[str] = field(default_factory=list)
    # STK001: call onde o desalinhamento foi introduzido sem compensacao.
    origin: Location | None = None
    # Objeto do achado (registrador, extern, label, simbolo): distingue achados do mesmo ID
    # na mesma linha e permite suprimir por nome em [suppress] ("arquivo:nome").
    subject: str | None = None
    # Chave do [suppress] que pegou o achado (so com api.check(..., keep_suppressed=True)).
    suppressed: str | None = None

    @property
    def severity(self) -> Severity:
        return RULES[self.id].severity

    def key(self) -> tuple[str, str, int]:
        return (self.id, self.location.file, self.location.line)

    def dedup_key(self) -> tuple[str, str, int, str | None]:
        """Identidade usada para eliminar duplicatas (mesmo ID, linha e objeto)."""
        return (*self.key(), self.subject)
