"""Indice SQLite (FTS5) da documentacao: gravacao, busca e leitura de paginas.

Tabelas:
    meta(key, value)                          versao do formato, fontes instaladas
    pages(id, library, title, kind, signature, parent, json)
    terms(term, page, anchor, weight)         termos exatos (diretiva, instrucao, macro...)

Palavras-chave de Page: "termo" (titulo da pagina), "termo#ancora" (subtitulo), "!" antes = o termo abre o titulo,
"@termo[#ancora]" (o '#' inicial do termo, como em "#include", faz parte dele: split_keyword)
(indice remissivo), "~texto" (texto livre, so no FTS).
    fts(id, title, keywords, body)            FTS5, unicode61

O nucleo em C (C7b) nao le SQLite: ``export_plain`` grava ao lado o ``docs.index``, com as mesmas
tabelas num formato simples que o core/docs/index.h descreve. ``write`` grava os dois.
"""

from __future__ import annotations

import json
import re
import sqlite3
import time
from pathlib import Path

from asmdbg.docs.model import Page, blocks_text, split_keyword

FORMAT = 1

_WEIGHT_PAGE = 2.6     # termo de codigo no titulo da propria pagina (3.0 se abre o titulo)
_WEIGHT_ANCHOR = 2.5   # termo de codigo num subtitulo da pagina (2.8 se abre o subtitulo)
_WEIGHT_INDEX = 2.0    # termo do indice remissivo (prefixo "@")
_WEIGHT_BODY = 1.0     # mencoes (ex.: mnemonico na tabela de instrucoes)


def write(path: Path, pages: list[Page], meta: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.unlink(missing_ok=True)
    con = sqlite3.connect(tmp)
    try:
        con.executescript("""
            CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT);
            CREATE TABLE pages(id TEXT PRIMARY KEY, library TEXT, title TEXT, kind TEXT,
                               signature TEXT, parent TEXT, json TEXT);
            CREATE TABLE terms(term TEXT, page TEXT, anchor TEXT, weight REAL);
            CREATE INDEX terms_term ON terms(term);
            CREATE VIRTUAL TABLE fts USING fts5(id UNINDEXED, title, keywords, body,
                                                tokenize="unicode61 remove_diacritics 2");
        """)
        for p in pages:
            con.execute("INSERT INTO pages VALUES(?,?,?,?,?,?,?)",
                        (p.id, p.library, p.title, p.kind, p.signature, p.parent,
                         json.dumps(p.to_json(), ensure_ascii=False, separators=(",", ":"))))
            weights: dict[tuple[str, str], float] = {}
            free: list[str] = []
            for k in p.keywords:
                if k.startswith("~"):
                    free.append(k[1:])
                    continue
                prefix, term, anchor = split_keyword(k)
                from_index = "@" in prefix
                lead = "!" in prefix
                w = _WEIGHT_INDEX if from_index else (_WEIGHT_ANCHOR if anchor else _WEIGHT_PAGE)
                if lead:
                    w = 2.8 if anchor else 3.0
                if p.kind == "section" and not anchor and p.id.split("/")[-1].startswith("F."):
                    w = _WEIGHT_BODY
                key = (term, anchor)
                weights[key] = max(weights.get(key, 0.0), w) + (0.01 if key in weights else 0.0)
            for (term, anchor), w in weights.items():
                con.execute("INSERT INTO terms VALUES(?,?,?,?)", (term, p.id, anchor, w))
            kw = " ".join(sorted({t for t, _ in weights} | set(free)))
            con.execute("INSERT INTO fts VALUES(?,?,?,?)", (p.id, p.title, kw, blocks_text(p.blocks)))
        meta = {**meta, "format": FORMAT}
        for k, v in meta.items():
            con.execute("INSERT INTO meta VALUES(?,?)", (k, json.dumps(v, ensure_ascii=False)))
        con.commit()
    finally:
        con.close()
    for attempt in range(10):
        try:
            tmp.replace(path)
            break
        except PermissionError:
            if attempt == 9:
                tmp.unlink(missing_ok=True)
                raise PermissionError(f"{path} esta aberto por outro programa (uma UI do asmdbg antiga?): "
                                      "feche-o e rode o build de novo") from None
            time.sleep(0.3)
    export_plain(path, plain_path(path))


PLAIN_HEADER = b"asmdbg docs index 1\n"


def plain_path(sqlite_path: Path) -> Path:
    return sqlite_path.with_name("docs.index")


def export_plain(sqlite_path: Path, out: Path) -> None:
    """docs.sqlite -> docs.index, o arquivo que o servidor em C le (formato em core/docs/index.h):
    cabecalho, campo meta e, por pagina na ordem do indice, os campos id, library, title, kind,
    signature, parent, keywords, body, json, a quantidade de termos e cada termo (term, anchor,
    weight). Campo = tamanho em bytes, ':', os bytes, '\\n'."""
    con = sqlite3.connect(sqlite_path)
    try:
        meta = {k: json.loads(v) for k, v in con.execute("SELECT key, value FROM meta ORDER BY rowid")}
        terms: dict[str, list[tuple[str, str, float]]] = {}
        for term, page, anchor, weight in con.execute("SELECT term, page, anchor, weight FROM terms ORDER BY rowid"):
            terms.setdefault(page, []).append((term, anchor, weight))
        fts = {pid: (kw, body) for pid, kw, body in con.execute("SELECT id, keywords, body FROM fts")}
        rows = con.execute("SELECT id, library, title, kind, signature, parent, json FROM pages ORDER BY rowid")
        parts: list[bytes] = [PLAIN_HEADER]

        def field(text: str) -> None:
            data = text.encode("utf-8")
            parts.append(b"%d:" % len(data) + data + b"\n")

        field(json.dumps(meta, ensure_ascii=False, separators=(",", ":")))
        for pid, library, title, kind, signature, parent, page_json in rows:
            keywords, body = fts[pid]
            for text in (pid, library, title, kind, signature, parent, keywords, body, page_json):
                field(text)
            mine = terms.get(pid, [])
            field(str(len(mine)))
            for term, anchor, weight in mine:
                field(term)
                field(anchor)
                field(repr(float(weight)))
    finally:
        con.close()
    tmp = out.with_name(out.name + ".tmp")
    tmp.write_bytes(b"".join(parts))
    tmp.replace(out)


class DocsIndex:
    def __init__(self, path: Path):
        if not path.exists():
            raise FileNotFoundError(f"{path} nao existe: rode 'asmdbg docs build'")
        self.path = path
        # copia o banco para a memoria: nenhum handle fica aberto no arquivo, entao um
        # 'asmdbg docs build' rodando ao lado (botao Instalar da UI) consegue substitui-lo
        self.con = sqlite3.connect(":memory:", check_same_thread=False)
        self.con.deserialize(path.read_bytes())

    def close(self) -> None:
        self.con.close()

    def meta(self) -> dict:
        return {k: json.loads(v) for k, v in self.con.execute("SELECT key, value FROM meta")}

    def libraries(self) -> list[dict]:
        rows = self.con.execute("SELECT library, COUNT(*) FROM pages GROUP BY library ORDER BY library")
        return [{"library": lib, "pages": n} for lib, n in rows]

    def page(self, pid: str) -> dict | None:
        row = self.con.execute("SELECT json FROM pages WHERE id = ?", (pid,)).fetchone()
        return json.loads(row[0]) if row else None

    def _title(self, pid: str) -> tuple[str, str, str] | None:
        return self.con.execute("SELECT title, library, kind FROM pages WHERE id = ?", (pid,)).fetchone()

    def search(self, query: str, limit: int = 50, library: str | None = None) -> list[dict]:
        """Termos exatos primeiro (nome identico, depois prefixo), depois FTS (bm25).

        Resultado: {id, anchor, title, section, library, kind, snippet}."""
        q = query.strip()
        if not q:
            return []
        out: list[dict] = []
        seen: set[tuple[str, str]] = set()
        lib_sql, lib_arg = _library_filter(library)

        def add(pid, anchor, title, lib, kind, snippet=""):
            key = (pid, anchor or "")
            if key in seen or len(out) >= limit:
                return
            seen.add(key)
            section = ""
            if anchor:
                page = self.page(pid)
                section = _anchor_title(page, anchor) if page else ""
            out.append({"id": pid, "anchor": anchor or "", "title": title, "section": section,
                        "library": lib, "kind": kind, "snippet": snippet})

        low = q.lower()
        for exact in (True, False):
            if exact:
                cond, arg = "t.term = ?", low
            else:
                cond, arg = "t.term LIKE ? ESCAPE '\\'", _like_prefix(low)
            rows = self.con.execute(
                f"SELECT t.page, t.anchor, p.title, p.library, p.kind, SUM(t.weight) w, MIN(length(t.term)) l "
                f"FROM terms t JOIN pages p ON p.id = t.page WHERE {cond} {lib_sql} "
                f"GROUP BY t.page, t.anchor ORDER BY l, w DESC, p.id LIMIT ?",
                [arg, *lib_arg, limit * 2]).fetchall()
            for pid, anchor, title, lib, kind, _w, _l in rows:
                add(pid, anchor, title, lib, kind)
        fq = _fts_query(q)
        if fq and len(out) < limit:
            try:
                rows = self.con.execute(
                    f"SELECT f.id, p.title, p.library, p.kind, "
                    f"snippet(fts, 3, '\u0002', '\u0003', '\u2026', 12) "
                    f"FROM fts f JOIN pages p ON p.id = f.id WHERE fts MATCH ? {lib_sql} "
                    f"ORDER BY bm25(fts, 10.0, 8.0, 1.0) LIMIT ?",
                    [fq, *lib_arg, limit]).fetchall()
            except sqlite3.OperationalError:
                rows = []
            for pid, title, lib, kind, snip in rows:
                add(pid, "", title, lib, kind, snip)
        return out

    def lookup(self, word: str, library: str | None = None) -> dict | None:
        """Melhor pagina para uma palavra do editor (F1): so termos exatos, depois FTS no titulo."""
        w = word.strip().lower()
        if not w:
            return None
        lib_sql, lib_arg = _library_filter(library)
        row = self.con.execute(
            f"SELECT t.page, t.anchor, p.title FROM terms t JOIN pages p ON p.id = t.page "
            f"WHERE t.term = ? {lib_sql} GROUP BY t.page, t.anchor "
            f"ORDER BY SUM(t.weight) DESC, p.id LIMIT 1", [w, *lib_arg]).fetchone()
        if row:
            return {"id": row[0], "anchor": row[1] or "", "title": row[2]}
        return None


def _library_filter(spec: str | None) -> tuple[str, list[str]]:
    """'nasm' | 'c,sdl3*' -> filtro SQL: lista separada por virgula, '*' no fim = prefixo."""
    if not spec:
        return "", []
    conds, args = [], []
    for item in (x.strip() for x in spec.split(",")):
        if not item:
            continue
        if item.endswith("*"):
            conds.append("p.library LIKE ? ESCAPE '\\'")
            args.append(_like_prefix(item[:-1]))
        else:
            conds.append("p.library = ?")
            args.append(item)
    return (f"AND ({' OR '.join(conds)})", args) if conds else ("", [])


def _anchor_title(page: dict, anchor: str) -> str:
    for b in page.get("blocks", []):
        if b.get("t") == "h" and b.get("id") == anchor:
            return "".join(s["x"] for s in b["spans"])
    return ""


def _like_prefix(s: str) -> str:
    return s.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "%"


def _fts_query(q: str) -> str:
    """Texto livre -> consulta FTS5: palavras entre aspas, a ultima com prefixo."""
    words = re.findall(r"[\w]+", q, re.UNICODE)
    if not words:
        return ""
    parts = ['"' + w.replace('"', "") + '"' for w in words]
    parts[-1] += "*"
    return " ".join(parts)
