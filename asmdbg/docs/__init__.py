"""Documentacao offline (D1-D4): fontes oficiais baixadas com versao e SHA256 fixos,
convertidas para um modelo unico de pagina e indexadas em SQLite FTS5.

Nada da documentacao fica no repositorio: tudo vai para ``docs_dir()``
(``%LOCALAPPDATA%\\asmdbg\\docs`` no Windows; ``ASMDBG_DOCS_DIR`` troca a pasta).

Modelo de pagina (JSON, o mesmo para todas as bibliotecas):

    {"id": "nasm/5.6", "library": "nasm", "title": "...", "kind": "section",
     "signature": "", "blocks": [bloco, ...]}

Blocos:
    {"t": "h", "level": 1-3, "id": ancora, "spans": [...]}
    {"t": "p", "spans": [...]}
    {"t": "list", "ordered": bool, "items": [[bloco, ...], ...], "labels": [str, ...] (opcional:
     marcador proprio por item, ex. "1)", "5-8)"; "" = so recuo, sem marcador)}
    {"t": "table", "header": bool, "rows": [[[span, ...], ...], ...]}
    {"t": "code", "lang": "nasm" | "c" | "shell" | "text", "text": "..."}
    {"t": "example", "variants": [{"lang": "c" | "nasm", "text": "..."}, ...], "official": bool,
     "missing": {"nasm": motivo} (opcional), "notes": {"nasm": [[span, ...], ...]} (opcional: notas
     da variante, ex. quando "wrt ..plt" ou "default rel" podem ser omitidos)}   exemplo de chamada; a UI mostra a variante escolhida
     no seletor C/NASM global (D3)
Span: {"x": texto (pode ter "\\n" = quebra de linha), "f": "" | "c" (codigo) | "i" | "b", "l": alvo do link (opcional)}.
Alvo de link interno = "pagina#ancora" (ancora opcional); externo = URL http(s).
"""
