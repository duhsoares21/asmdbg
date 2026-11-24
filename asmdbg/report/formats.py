"""Relatorios: texto legivel, JSON e SARIF 2.1.0."""

from __future__ import annotations

import json

from asmdbg import __version__
from asmdbg.catalog import RULES
from asmdbg.findings import Finding

SARIF_SCHEMA = "https://json.schemastore.org/sarif-2.1.0.json"


def to_text(findings: list[Finding]) -> str:
    lines = []
    for f in findings:
        head = f"{f.location.file}:{f.location.line}: {f.severity.value} {f.id}: {f.message}"
        if f.function:
            head += f" [em {f.function}]"
        lines.append(head)
        if f.chain:
            lines.append("    cadeia: " + " -> ".join(f.chain))
        if f.origin is not None:
            lines.append(f"    origem: {f.origin.file}:{f.origin.line} (call onde o desalinhamento entrou)")
        for r in f.related:
            lines.append(f"    relacionado: {r.file}:{r.line}")
        lines.append(f"    como corrigir: {RULES[f.id].hint}")
    errors = sum(1 for f in findings if f.severity.value == "error")
    lines.append(f"{len(findings)} achado(s): {errors} erro(s), {len(findings) - errors} aviso(s)")
    return "\n".join(lines) + "\n"


def _loc(file: str, line: int) -> dict:
    return {"file": file, "line": line}


def to_dict(f: Finding) -> dict:
    return {
        "id": f.id,
        "title": RULES[f.id].title,
        "hint": RULES[f.id].hint,
        "severity": f.severity.value,
        "message": f.message,
        "location": _loc(f.location.file, f.location.line),
        "function": f.function,
        "subject": f.subject,
        "chain": f.chain,
        "origin": _loc(f.origin.file, f.origin.line) if f.origin else None,
        "related": [_loc(r.file, r.line) for r in f.related],
    }


def to_json(findings: list[Finding]) -> str:
    return json.dumps({"tool": "asmdbg", "version": __version__, "findings": [to_dict(f) for f in findings]},
                      indent=2, ensure_ascii=False) + "\n"


def _phys(file: str, line: int) -> dict:
    return {"physicalLocation": {"artifactLocation": {"uri": file, "uriBaseId": "SRCROOT"}, "region": {"startLine": line}}}


def to_sarif(findings: list[Finding]) -> str:
    used = sorted({f.id for f in findings} | set(RULES))
    rules = [
        {
            "id": rid,
            "name": rid,
            "shortDescription": {"text": RULES[rid].title},
            "help": {"text": RULES[rid].hint},
            "defaultConfiguration": {"level": "error" if RULES[rid].severity.value == "error" else "warning"},
        }
        for rid in used
    ]
    index = {rid: k for k, rid in enumerate(used)}
    results = []
    for f in findings:
        msg = f.message
        if f.chain:
            msg += " (cadeia: " + " -> ".join(f.chain) + ")"
        res = {
            "ruleId": f.id,
            "ruleIndex": index[f.id],
            "level": "error" if f.severity.value == "error" else "warning",
            "message": {"text": msg},
            "locations": [_phys(f.location.file, f.location.line)],
        }
        rel = [r for r in f.related] + ([f.origin] if f.origin else [])
        if rel:
            res["relatedLocations"] = [dict(_phys(r.file, r.line), id=k) for k, r in enumerate(rel)]
        if f.function:
            res["properties"] = {"function": f.function}
        results.append(res)
    doc = {
        "$schema": SARIF_SCHEMA,
        "version": "2.1.0",
        "runs": [{
            "tool": {"driver": {"name": "asmdbg", "version": __version__, "informationUri": "https://example.invalid/asmdbg",
                                "rules": rules}},
            "originalUriBaseIds": {"SRCROOT": {"uri": "./"}},
            "results": results,
        }],
    }
    return json.dumps(doc, indent=2, ensure_ascii=False) + "\n"


FORMATS = {"text": to_text, "json": to_json, "sarif": to_sarif}
