"""Catalogo de deteccoes: fonte de verdade em codigo (ID, titulo, severidade).

A especificacao completa (definicao, onde reporta, o que nao reporta) esta em docs/REGRAS.md;
tests/test_docs_sync.py garante que o documento, o README e o corpus listam exatamente estas
regras, com os mesmos titulos e severidades.
"""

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
    phase: str  # fase que criou a deteccao


RULES: dict[str, Rule] = {
    r.id: r
    for r in (
        Rule("STK001", "call com RSP desalinhado", Severity.ERROR, "F2"),
        Rule("STK002", "alinhamento correto por acaso (dois erros se anulam)", Severity.WARNING, "F2"),
        Rule("STK003", "profundidade de pilha diferente entre caminhos", Severity.ERROR, "F2"),
        Rule("STK004", "salto para label de outra função", Severity.WARNING, "F2"),
        Rule("STK005", "call Win64 sem shadow space de 32 bytes", Severity.ERROR, "F2"),
        Rule("STK006", "análise de pilha inconclusiva (salto indireto ou RSP dinâmico)", Severity.WARNING, "F2"),
        Rule("STK007", "escrita sobrescreve endereço de retorno salvo", Severity.ERROR, "pós-F9"),
        Rule("STK008", "escrita abaixo da área de pilha reservada", Severity.WARNING, "pós-F9"),
        Rule("FLAGS001", "salto condicional usa flags sobrescritas", Severity.WARNING, "pós-F9"),
        Rule("ABI001", "callee-saved alterado sem restaurar", Severity.ERROR, "F3"),
        Rule("ABI002", "caller-saved usado após call como se preservado", Severity.ERROR, "F3"),
        Rule("ABI003", "direction flag ativo em call ou retorno", Severity.ERROR, "pós-F9"),
        Rule("ABI004", "XMM6-XMM15 não preservado pela função Win64", Severity.ERROR, "pós-F9"),
        Rule("PRT001", "argumento com valor de outro parâmetro/tipo incompatível", Severity.ERROR, "F3"),
        Rule("PRT002", "nível de ponteiro trocado (valor vs endereço)", Severity.ERROR, "F3"),
        Rule("PRT003", "int/float no banco de registradores errado", Severity.ERROR, "F3"),
        Rule("PRT004", "retorno testado com largura errada", Severity.ERROR, "F3"),
        Rule("MEM001", "escrita maior que o símbolo", Severity.ERROR, "F4"),
        Rule("MEM002", "leitura maior que o símbolo", Severity.ERROR, "F4"),
        Rule("MEM003", "acesso com offset constante fora do símbolo", Severity.ERROR, "F4"),
        Rule("MEM004", "operando de memória sem tamanho: NASM assume byte", Severity.ERROR, "F4"),
        Rule("MEM006", "acesso ultrapassa campo de estrutura ou elemento de array", Severity.ERROR, "pós-F9"),
        Rule("MEM007", "acesso parcial a campo de estrutura", Severity.WARNING, "pós-F9"),
        Rule("MEM008", "acesso SIMD alinhado com endereço desalinhado", Severity.ERROR, "pós-F9"),
        Rule("MEM010", "acesso usa registrador diferente do índice escalado", Severity.WARNING, "pós-F9"),
        Rule("HYG001", "extern sem definição no projeto nem em bibliotecas", Severity.ERROR, "F4"),
        Rule("HYG002", "%define apontando para símbolo não declarado", Severity.WARNING, "F4"),
        Rule("HYG003", "extern não usado", Severity.WARNING, "F4"),
        Rule("HYG004", "global sem definição correspondente", Severity.WARNING, "pós-F9"),
        Rule("HYG005", "label NASM sem dois-pontos", Severity.WARNING, "pós-F9"),
    )
}
