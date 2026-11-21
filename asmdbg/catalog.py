"""Catalogo de deteccoes. Fonte de verdade em codigo; a especificacao completa
(definicao, local do relatorio, excecoes) esta em docs/CONTINUIDADE.md."""

from __future__ import annotations

from dataclasses import dataclass
from enum import Enum


class Severity(str, Enum):
    ERROR = "error"
    WARNING = "warning"


@dataclass(frozen=True)
class Rule:
    id: str
    title: str
    severity: Severity
    phase: str  # fase que implementa a deteccao


RULES: dict[str, Rule] = {
    r.id: r
    for r in (
        Rule("STK001", "call com RSP desalinhado", Severity.ERROR, "F2"),
        Rule("STK002", "alinhamento correto por acaso (dois erros se anulam)", Severity.WARNING, "F2"),
        Rule("STK003", "profundidade de pilha diferente entre caminhos", Severity.ERROR, "F2"),
        Rule("STK004", "jmp para label de outra funcao", Severity.WARNING, "F2"),
        Rule("STK005", "call Win64 sem shadow space de 32 bytes", Severity.ERROR, "F2"),
        Rule("STK006", "analise de pilha inconclusiva (salto indireto ou RSP dinamico)", Severity.WARNING, "F2"),
        Rule("ABI001", "callee-saved alterado sem restaurar", Severity.ERROR, "F3"),
        Rule("ABI002", "caller-saved usado apos call como se preservado", Severity.ERROR, "F3"),
        Rule("PRT001", "argumento com valor de outro parametro/tipo incompativel", Severity.ERROR, "F3"),
        Rule("PRT002", "nivel de ponteiro trocado (valor vs endereco)", Severity.ERROR, "F3"),
        Rule("PRT003", "int/float no banco de registradores errado", Severity.ERROR, "F3"),
        Rule("PRT004", "retorno testado com largura errada", Severity.ERROR, "F3"),
        Rule("MEM001", "escrita maior que o simbolo", Severity.ERROR, "F4"),
        Rule("MEM002", "leitura maior que o simbolo", Severity.ERROR, "F4"),
        Rule("MEM003", "offset + largura passa do fim do simbolo", Severity.ERROR, "F4"),
        Rule("MEM004", "operando de memoria sem tamanho: NASM assume byte", Severity.ERROR, "F4"),
        Rule("HYG001", "extern sem definicao no projeto nem em bibliotecas", Severity.ERROR, "F4"),
        Rule("HYG002", "%define apontando para simbolo nao declarado", Severity.WARNING, "F4"),
        Rule("HYG003", "extern nao usado", Severity.WARNING, "F4"),
    )
}
