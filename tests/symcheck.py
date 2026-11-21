"""Conferencia da tabela de simbolos do front-end com a do objeto montado pelo NASM."""

from __future__ import annotations

from asmdbg.frontend.symbols import ABS, SymbolTable
from objsyms import ABS as OBJ_ABS, UND, ObjSymbols


def _obj_sizes(obj: ObjSymbols, local_of) -> dict[str, int]:
    """Tamanhos pela regra do catalogo, calculados a partir dos offsets do objeto."""
    by_sec: dict[str, list[tuple[int, str]]] = {}
    for name, (sec, val) in obj.symbols.items():
        if sec in (OBJ_ABS, UND) or name.startswith(".."):
            continue
        by_sec.setdefault(sec, []).append((val, name))
    out: dict[str, int] = {}
    for sec, syms in by_sec.items():
        syms.sort()
        end = obj.sections.get(sec, 0)
        for k, (val, name) in enumerate(syms):
            stop = end
            for v2, n2 in syms[k + 1 :]:
                if v2 > val and (local_of(name) or not local_of(n2)):
                    stop = v2
                    break
            out[name] = stop - val
    return out


def compare_with_object(table: SymbolTable, obj: ObjSymbols) -> tuple[list[str], dict[str, int]]:
    """Devolve (problemas, contagens do que foi conferido)."""
    problems: list[str] = []
    stats = {"valores": 0, "codigo_so_secao": 0, "tamanhos": 0, "secoes": 0, "externs": 0}
    ours = {n: s for n, s in table.symbols.items() if s.kind not in ("extern", "common")}
    for name, (sec, val) in obj.symbols.items():
        if sec == UND:
            if name not in table.externs:
                problems.append(f"extern {name} nao registrado")
            else:
                stats["externs"] += 1
            continue
        s = ours.get(name)
        if s is None:
            problems.append(f"{name} ausente ({sec}:{val:#x})")
            continue
        exp_sec = ABS if sec == OBJ_ABS else sec
        if s.section != exp_sec:
            problems.append(f"{name}: secao {s.section} != {exp_sec}")
        elif s.value is None:
            sect = table.sections.get(sec)
            if sect is None or not sect.has_code:
                problems.append(f"{name}: valor desconhecido fora de secao de codigo")
            else:
                stats["codigo_so_secao"] += 1
        elif s.value != val:
            problems.append(f"{name}: valor {s.value:#x} != {val:#x}")
        else:
            stats["valores"] += 1
    for name in ours:
        if name not in obj.symbols:
            problems.append(f"{name} nao existe no objeto")
    for name, size in obj.sections.items():
        sect = table.sections.get(name)
        if sect is None:
            if size:
                problems.append(f"secao {name} ({size} bytes) ausente")
            continue
        if sect.size is None:
            if not sect.has_code:
                problems.append(f"secao {name}: tamanho desconhecido sem codigo")
        elif sect.size != size:
            problems.append(f"secao {name}: tamanho {sect.size} != {size}")
        else:
            stats["secoes"] += 1
    ref = _obj_sizes(obj, lambda n: ours[n].local if n in ours else False)
    for name, s in ours.items():
        if s.section in (None, ABS) or s.special or s.kind != "label":
            continue
        sect = table.sections.get(s.section)
        if sect is not None and sect.has_code:
            continue
        if name in ref and s.size != ref[name]:
            problems.append(f"{name}: tamanho {s.size} != {ref[name]}")
        elif name in ref:
            stats["tamanhos"] += 1
    obj_globals = obj.globals
    our_globals = {n for n, s in ours.items() if s.scope == "global"}
    if obj_globals != our_globals:
        problems.append(f"globals divergem: so no objeto {sorted(obj_globals - our_globals)}, so aqui {sorted(our_globals - obj_globals)}")
    return problems, stats
