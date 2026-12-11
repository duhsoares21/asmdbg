"""Linker OMF -> MZ (X7): liga os objetos do ``nasm -f obj`` num programa DOS .EXE.

Escrito no projeto (sem linker externo), para o subconjunto de OMF que o NASM gera: THEADR, COMENT,
LNAMES, SEGDEF, GRPDEF, EXTDEF, PUBDEF, LEDATA, LIDATA, FIXUPP (com THREAD) e MODEND, nas versoes de
16 e 32 bits dos registros. COMDEF (variaveis comuns) vira um segmento BSS proprio.

Como o LINK da Microsoft:
- segmentos com o mesmo nome e classe e combinacao publica/pilha sao concatenados (cada contribuicao
  com o alinhamento do seu SEGDEF); combinacao comum sobrepoe; privada fica separada;
- ordem na imagem: por classe, na ordem em que a classe aparece; dentro da classe, na ordem dos
  segmentos;
- o quadro (frame) de um segmento e o paragrafo em que ele comeca (``linear >> 4``); offsets dentro dele
  contam a partir desse paragrafo. Grupo: quadro do primeiro segmento do grupo;
- correcoes somam ao conteudo do LEDATA (o NASM grava ali o deslocamento); base de segmento vira uma
  relocacao no cabecalho MZ;
- pilha: segmento com combinacao ``stack`` (SS:SP no fim dele); ponto de entrada: o MODEND com endereco
  de inicio (``..start`` no NASM).

``link`` devolve o resultado com o mapa (segmentos, contribuicoes de cada objeto, publicos) que o mapa
endereco <-> linha do depurador usa.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from pathlib import Path


class OmfError(Exception):
    pass


# ----------------------------------------------------------------- leitura
@dataclass
class SegDef:
    name: str
    cls: str
    align: int      # bytes (1, 2, 4, 16, 256; 0 = absoluto)
    combine: int    # 0 privado, 2/4/7 publico, 5 pilha, 6 comum
    length: int
    use32: bool = False


@dataclass
class Fixup:
    data_off: int     # offset do registro de dados (LEDATA/LIDATA) dentro do segmento
    loc_off: int      # offset da correcao dentro dos dados
    location: int     # 0 byte baixo, 1 offset16, 2 base, 3 ptr16:16, 4 byte alto, 5 offset16, 9 offset32, 13 offset32
    seg_rel: bool     # M = 1: relativo ao segmento; 0: relativo a si mesmo
    frame: tuple[int, int]   # (metodo, indice)
    target: tuple[int, int]  # (metodo 0..2 = seg/grp/ext, indice)
    disp: int
    seg: int          # segmento (indice do SEGDEF) dos dados


@dataclass
class ObjModule:
    path: str
    name: str = ""
    lnames: list[str] = field(default_factory=lambda: [""])
    segs: list[SegDef] = field(default_factory=lambda: [None])  # type: ignore[list-item]  # indice 1..n
    groups: list[tuple[str, list[int]]] = field(default_factory=lambda: [None])  # type: ignore[list-item]
    exts: list[str] = field(default_factory=lambda: [""])
    pubs: dict[str, tuple[int, int, int]] = field(default_factory=dict)  # nome -> (grupo, seg, offset)
    data: list[tuple[int, int, bytes]] = field(default_factory=list)      # (seg, offset, bytes)
    fixups: list[Fixup] = field(default_factory=list)
    start: tuple[tuple[int, int], tuple[int, int], int] | None = None     # (frame, target, disp)
    comdefs: list[tuple[str, int]] = field(default_factory=list)


class _Reader:
    def __init__(self, b: bytes, big: bool):
        self.b, self.p, self.big = b, 0, big

    def more(self) -> bool:
        return self.p < len(self.b)

    def u8(self) -> int:
        v = self.b[self.p]
        self.p += 1
        return v

    def u16(self) -> int:
        v = struct.unpack_from("<H", self.b, self.p)[0]
        self.p += 2
        return v

    def u32(self) -> int:
        v = struct.unpack_from("<I", self.b, self.p)[0]
        self.p += 4
        return v

    def off(self) -> int:
        return self.u32() if self.big else self.u16()

    def idx(self) -> int:
        v = self.u8()
        if v & 0x80:
            v = ((v & 0x7F) << 8) | self.u8()
        return v

    def name(self) -> str:
        n = self.u8()
        s = self.b[self.p:self.p + n].decode("latin-1")
        self.p += n
        return s

    def rest(self) -> bytes:
        v = self.b[self.p:]
        self.p = len(self.b)
        return v


_ALIGN = {0: 0, 1: 1, 2: 2, 3: 16, 4: 256, 5: 4, 6: 4096}


def read_obj(data: bytes, path: str = "") -> ObjModule:
    mod = ObjModule(path)
    p = 0
    last: tuple[int, int, int] | None = None   # (seg, offset, tamanho) do ultimo LEDATA/LIDATA
    threads = {("F", k): (0, 0) for k in range(4)} | {("T", k): (0, 0) for k in range(4)}
    while p + 3 <= len(data):
        typ = data[p]
        n = struct.unpack_from("<H", data, p + 1)[0]
        body = data[p + 3:p + 3 + n - 1]
        p += 3 + n
        big = bool(typ & 1)
        r = _Reader(body, big)
        t = typ & ~1
        if t == 0x80:                                     # THEADR
            mod.name = r.name()
        elif t == 0x96:                                   # LNAMES
            while r.more():
                mod.lnames.append(r.name())
        elif t == 0x98:                                   # SEGDEF
            acbp = r.u8()
            a, c = acbp >> 5, (acbp >> 2) & 7
            if a == 0:                                    # segment x absolute=NNNN: nao vai para a imagem
                r.u16(), r.u8()
            length = r.off()
            if acbp & 2 and length == 0:
                length = 0x10000 if not big else 1 << 32
            name, cls = mod.lnames[r.idx()], mod.lnames[r.idx()]
            r.idx()
            if a == 0:
                raise OmfError(f"{Path(path).name}: segmento absoluto {name} (absolute=) nao suportado pelo linker "
                               "do asmdbg; para acessar um endereco fixo, carregue o segmento num registrador "
                               "(mov ax, 0B800h / mov es, ax)")
            mod.segs.append(SegDef(name, cls, _ALIGN.get(a, 16), c, length, bool(acbp & 1)))
        elif t == 0x9A:                                   # GRPDEF
            gname = mod.lnames[r.idx()]
            members = []
            while r.more():
                if r.u8() == 0xFF:
                    members.append(r.idx())
            mod.groups.append((gname, members))
        elif t in (0x8C, 0xB4):                           # EXTDEF / LEXTDEF
            while r.more():
                mod.exts.append(r.name())
                r.idx()
        elif t == 0xB0:                                   # COMDEF
            while r.more():
                name = r.name()
                r.idx()
                kind = r.u8()

                def leaf() -> int:
                    v = r.u8()
                    if v < 0x80:
                        return v
                    k = {0x81: 2, 0x84: 3, 0x88: 4}[v]
                    out = int.from_bytes(r.b[r.p:r.p + k], "little")
                    r.p += k
                    return out
                size = leaf() * leaf() if kind == 0x61 else leaf()
                mod.comdefs.append((name, size))
                mod.exts.append(name)
        elif t in (0x90, 0xB6):                           # PUBDEF / LPUBDEF
            grp, seg = r.idx(), r.idx()
            if grp == 0 and seg == 0:
                r.u16()
            while r.more():
                name = r.name()
                off = r.off()
                r.idx()
                mod.pubs[name] = (grp, seg, off)
        elif t == 0xA0:                                   # LEDATA
            seg = r.idx()
            off = r.off()
            chunk = r.rest()
            mod.data.append((seg, off, chunk))
            last = (seg, off, len(chunk))
        elif t == 0xA2:                                   # LIDATA
            seg = r.idx()
            off = r.off()

            def block() -> bytes:
                rep = r.off()
                cnt = r.u16()
                if cnt == 0:
                    k = r.u8()
                    content = r.b[r.p:r.p + k]
                    r.p += k
                else:
                    content = b"".join(block() for _ in range(cnt))
                return content * rep
            chunk = b""
            while r.more():
                chunk += block()
            mod.data.append((seg, off, chunk))
            last = (seg, off, len(chunk))
        elif t == 0x9C:                                   # FIXUPP
            while r.more():
                b0 = r.u8()
                if not b0 & 0x80:                         # THREAD
                    method = (b0 >> 2) & 7
                    which = "F" if b0 & 0x40 else "T"
                    index = r.idx() if (which == "F" and method < 3) or (which == "T" and method < 3) else 0
                    threads[(which, b0 & 3)] = (method, index)
                    continue
                b1 = r.u8()
                locat = (b0 << 8) | b1
                seg_rel = bool(locat & 0x4000)
                location = (locat >> 10) & 0xF
                loc_off = locat & 0x3FF
                fd = r.u8()
                if fd & 0x80:
                    frame = threads[("F", (fd >> 4) & 3)]
                else:
                    fm = (fd >> 4) & 7
                    frame = (fm, r.idx() if fm < 3 else 0)
                if fd & 0x08:
                    tm, ti = threads[("T", fd & 3)]
                    tm &= 3
                else:
                    tm = fd & 3
                    ti = r.idx()
                disp = 0 if fd & 0x04 else r.off()
                if last is None:
                    raise OmfError(f"{path}: FIXUPP sem registro de dados antes")
                mod.fixups.append(Fixup(last[1], loc_off, location, seg_rel, frame, (tm, ti), disp, last[0]))
        elif t == 0x8A:                                   # MODEND
            if r.more():
                attr = r.u8()
                if attr & 0x40:
                    fd = r.u8()
                    fm = (fd >> 4) & 7
                    frame = (fm, r.idx() if fm < 3 else 0)
                    tm = fd & 3
                    ti = r.idx()
                    disp = 0 if fd & 0x04 else r.off()
                    mod.start = (frame, (tm, ti), disp)
            break
    return mod


# ----------------------------------------------------------------- ligacao
@dataclass
class OutSeg:
    name: str
    cls: str
    combine: int
    align: int
    start: int = 0      # linear na imagem (0 = inicio da imagem carregada)
    size: int = 0
    use32: bool = False

    @property
    def frame(self) -> int:
        return self.start >> 4


@dataclass
class LinkResult:
    exe: bytes
    segments: list[OutSeg]
    contribs: dict[tuple[int, str], int]       # (objeto, segmento) -> linear na imagem
    publics: dict[str, tuple[int, int]]        # nome -> (quadro relativo a imagem, offset)
    entry: tuple[int, int]                     # CS:IP relativos a imagem
    stack: tuple[int, int]                     # SS:SP relativos a imagem
    relocs: list[tuple[int, int]]
    image_size: int
    warnings: list[str] = field(default_factory=list)
    groups: dict[str, int] = field(default_factory=dict)   # grupo -> quadro relativo a imagem

    def map_text(self) -> str:
        lines = [" Start  Stop   Length Name               Class", ""]
        for s in self.segments:
            lines.append(f" {s.start:05X}H {max(s.start + s.size - 1, s.start):05X}H {s.size:05X}H {s.name:<18} {s.cls}")
        if self.groups:
            lines += ["", " Origin   Group"]
            for g, fr in sorted(self.groups.items(), key=lambda kv: kv[1]):
                lines.append(f" {fr:04X}:0  {g}")
        lines += ["", "  Address         Publics by Value", ""]
        for name, (fr, off) in sorted(self.publics.items(), key=lambda kv: (kv[1][0] * 16 + kv[1][1], kv[0])):
            lines.append(f"  {fr:04X}:{off:04X}       {name}")
        lines += ["", f"Program entry point at {self.entry[0]:04X}:{self.entry[1]:04X}",
                  f"Stack at {self.stack[0]:04X}:{self.stack[1]:04X}"]
        return "\n".join(lines) + "\n"


def link(modules: list[ObjModule]) -> LinkResult:
    warnings: list[str] = []
    # segmentos de saida (nome, classe) na ordem de aparicao; privados ficam um por contribuicao
    out: list[OutSeg] = []
    key_of: dict[tuple[str, str], OutSeg] = {}
    parts: list[tuple[int, int, OutSeg]] = []   # (modulo, indice do SEGDEF, segmento de saida)
    for mi, mod in enumerate(modules):
        for si, sd in enumerate(mod.segs):
            if sd is None:
                continue
            key = (sd.name.upper(), sd.cls.upper())
            seg = key_of.get(key) if sd.combine != 0 else None
            if seg is None:
                seg = OutSeg(sd.name, sd.cls, sd.combine, max(sd.align, 1), use32=sd.use32)
                out.append(seg)
                if sd.combine != 0:
                    key_of[key] = seg
            seg.align = max(seg.align, sd.align)     # o segmento comeca no maior alinhamento pedido
            parts.append((mi, si, seg))
        for name, size in mod.comdefs:          # variavel comum: segmento c_common da classe BSS
            key = ("C_COMMON", "BSS")
            seg = key_of.get(key)
            if seg is None:
                seg = OutSeg("c_common", "BSS", 2, 2)
                out.append(seg)
                key_of[key] = seg
    # ordem: por classe (na ordem da primeira aparicao); pilha e BSS por ultimo, como o DOSSEG faz
    classes: list[str] = []
    for s in out:
        if s.cls.upper() not in classes:
            classes.append(s.cls.upper())
    order = sorted(out, key=lambda s: (s.combine == 5, s.cls.upper() == "BSS", classes.index(s.cls.upper())))
    # tamanhos e posicao de cada contribuicao
    contrib: dict[tuple[int, int], int] = {}     # (modulo, SEGDEF) -> offset dentro do segmento de saida
    common_size: dict[str, int] = {}
    seg_len: dict[int, int] = {id(s): 0 for s in out}
    for mi, si, seg in parts:
        sd = modules[mi].segs[si]
        cur = seg_len[id(seg)]
        if seg.combine == 6:                         # comum: sobrepoe
            contrib[(mi, si)] = 0
            seg_len[id(seg)] = max(cur, sd.length)
            continue
        a = max(sd.align, 1)
        cur = (cur + a - 1) // a * a
        contrib[(mi, si)] = cur
        seg_len[id(seg)] = cur + sd.length
    comdef_at: dict[str, tuple[OutSeg, int]] = {}
    for mod in modules:
        for name, size in mod.comdefs:
            seg = key_of[("C_COMMON", "BSS")]
            if name not in comdef_at:
                cur = (seg_len[id(seg)] + 1) // 2 * 2
                comdef_at[name] = (seg, cur)
                seg_len[id(seg)] = cur + size
            common_size[name] = max(common_size.get(name, 0), size)
    pos = 0
    for s in order:
        a = s.align if s.align > 0 else 16
        pos = (pos + a - 1) // a * a
        s.start = pos
        s.size = seg_len[id(s)]
        pos += s.size
        if s.size > 0x10000 and not s.use32:
            warnings.append(f"segmento {s.name} com {s.size} bytes: passa de 64 KiB")
    total = pos

    def part_linear(mi: int, si: int) -> int:
        seg = next(o for m, i, o in parts if m == mi and i == si)
        return seg.start + contrib[(mi, si)]

    seg_of = {(mi, si): o for mi, si, o in parts}
    # grupos: quadro = paragrafo do primeiro segmento (menor endereco) do grupo
    group_frame: dict[str, int] = {}
    group_members: dict[str, set[int]] = {}
    for mi, mod in enumerate(modules):
        for g in mod.groups[1:]:
            gname, members = g
            ids = group_members.setdefault(gname.upper(), set())
            for si in members:
                ids.add(id(seg_of[(mi, si)]))
    # como no LINK da Microsoft: as variaveis comuns (COMDEF) entram no DGROUP quando ele existe
    if "DGROUP" in group_members and ("C_COMMON", "BSS") in key_of:
        group_members["DGROUP"].add(id(key_of[("C_COMMON", "BSS")]))
    for gname, ids in group_members.items():
        segs = [s for s in out if id(s) in ids]
        group_frame[gname] = min(s.start for s in segs) >> 4 if segs else 0
        span = max(s.start + s.size for s in segs) - (group_frame[gname] << 4) if segs else 0
        if span > 0x10000:
            warnings.append(f"grupo {gname} com {span} bytes: passa de 64 KiB")
    # publicos: linear e quadro (do grupo quando declarado com grupo)
    pub_linear: dict[str, int] = {}
    pub_frame: dict[str, int] = {}
    for mi, mod in enumerate(modules):
        for name, (grp, si, off) in mod.pubs.items():
            if si == 0:
                warnings.append(f"publico absoluto {name} ignorado")
                continue
            if name in pub_linear:
                raise OmfError(f"simbolo publico {name} definido em mais de um objeto")
            lin = part_linear(mi, si) + off
            pub_linear[name] = lin
            pub_frame[name] = group_frame[modules[mi].groups[grp][0].upper()] if grp else seg_of[(mi, si)].frame
    for name, (seg, at) in comdef_at.items():
        if name not in pub_linear:
            pub_linear[name] = seg.start + at
            pub_frame[name] = group_frame.get("DGROUP", seg.frame) if "DGROUP" in group_members else seg.frame
    missing = sorted({e for mod in modules for e in mod.exts[1:] if e and e not in pub_linear})
    if missing:
        raise OmfError("simbolo externo sem definicao: " + ", ".join(missing))

    image = bytearray(total)
    filled = 0
    for mi, mod in enumerate(modules):
        for si, off, chunk in mod.data:
            lin = part_linear(mi, si) + off
            image[lin:lin + len(chunk)] = chunk
            if chunk:
                filled = max(filled, lin + len(chunk))

    def frame_of(mi: int, method: int, index: int, data_seg: int, target_frame: int) -> int:
        mod = modules[mi]
        if method == 0:
            return seg_of[(mi, index)].frame
        if method == 1:
            return group_frame[mod.groups[index][0].upper()]
        if method == 2:
            return pub_frame[mod.exts[index]]
        if method == 4:
            return seg_of[(mi, data_seg)].frame
        if method == 5:
            return target_frame
        raise OmfError(f"{mod.path}: metodo de quadro {method} nao suportado")

    def target_of(mi: int, method: int, index: int) -> tuple[int, int]:
        """(linear, quadro natural) do alvo."""
        mod = modules[mi]
        if method == 0:
            s = seg_of[(mi, index)]
            return part_linear(mi, index), s.frame
        if method == 1:
            f = group_frame[mod.groups[index][0].upper()]
            return f << 4, f
        if method == 2:
            name = mod.exts[index]
            return pub_linear[name], pub_frame[name]
        raise OmfError(f"{mod.path}: metodo de alvo {method} nao suportado")

    relocs: list[tuple[int, int]] = []
    for mi, mod in enumerate(modules):
        for fx in mod.fixups:
            at = part_linear(mi, fx.seg) + fx.data_off + fx.loc_off
            tlin, tframe = target_of(mi, fx.target[0], fx.target[1])
            tlin += fx.disp
            frame = frame_of(mi, fx.frame[0], fx.frame[1], fx.seg, tframe)
            loc = fx.location
            here_frame = seg_of[(mi, fx.seg)].frame

            def add16(pos: int, v: int) -> None:
                w = (image[pos] | image[pos + 1] << 8) + v
                image[pos:pos + 2] = (w & 0xFFFF).to_bytes(2, "little")

            if loc in (1, 5, 0, 4, 9, 13):
                if fx.seg_rel:
                    v = tlin - (frame << 4)
                else:
                    size = {0: 1, 4: 1, 9: 4, 13: 4}.get(loc, 2)
                    v = tlin - (at + size)
                if loc in (1, 5):
                    if fx.seg_rel and not 0 <= v <= 0xFFFF:
                        warnings.append(f"{Path(mod.path).name}: offset fora do quadro em {at:05X}h")
                    add16(at, v)
                elif loc == 0:
                    image[at] = (image[at] + v) & 0xFF
                elif loc == 4:
                    image[at] = (image[at] + (v >> 8)) & 0xFF
                else:
                    w = int.from_bytes(image[at:at + 4], "little") + v
                    image[at:at + 4] = (w & 0xFFFFFFFF).to_bytes(4, "little")
            elif loc == 2:
                add16(at, frame if fx.frame[0] != 5 else tframe)
                relocs.append((here_frame, at - (here_frame << 4)))
            elif loc == 3:
                add16(at, tlin - (frame << 4))
                add16(at + 2, frame)
                relocs.append((here_frame, at + 2 - (here_frame << 4)))
            else:
                raise OmfError(f"{Path(mod.path).name}: tipo de correcao {loc} nao suportado")
            filled = max(filled, at + 4)
    # entrada e pilha
    entry = None
    for mi, mod in enumerate(modules):
        if mod.start is not None:
            if entry is not None:
                raise OmfError("mais de um ponto de entrada (..start) entre os objetos")
            (fm, fi), (tm, ti), disp = mod.start
            tlin, tframe = target_of(mi, tm, ti)
            tlin += disp
            frame = frame_of(mi, fm, fi, 0, tframe) if fm != 4 else tframe
            entry = (frame, tlin - (frame << 4))
    if entry is None:
        raise OmfError("sem ponto de entrada: marque o inicio do programa com o label ..start")
    stacks = [s for s in out if s.combine == 5]
    if stacks:
        st = stacks[0]
        stack = (st.frame, st.start + st.size - (st.frame << 4))
        if stack[1] > 0xFFFF:
            stack = (st.frame, 0xFFFE)
    else:
        warnings.append("sem segmento de pilha (segment stack stack): o DOS usa SS = inicio do programa e SP = 0")
        stack = (0, 0)
    image_size = min(max(filled, 1), total)
    exe = _mz(bytes(image[:image_size]), relocs, total - image_size, entry, stack)
    contribs = {(mi, modules[mi].segs[si].name): part_linear(mi, si) for mi, si, _o in parts}
    publics = {n: (pub_frame[n], pub_linear[n] - (pub_frame[n] << 4)) for n in pub_linear}
    return LinkResult(exe, order, contribs, publics, entry, stack, relocs, image_size, warnings, dict(group_frame))


def _mz(image: bytes, relocs: list[tuple[int, int]], bss: int, entry: tuple[int, int], stack: tuple[int, int]) -> bytes:
    nrel = len(relocs)
    hdr_paras = (0x1C + 4 * nrel + 15) // 16
    hdr_size = hdr_paras * 16
    total = hdr_size + len(image)
    min_alloc = (bss + 15) // 16
    header = struct.pack("<2s13H", b"MZ", total % 512, (total + 511) // 512, nrel, hdr_paras, min_alloc, 0xFFFF,
                         stack[0], stack[1], 0, entry[1], entry[0], 0x1C, 0)
    rel = b"".join(struct.pack("<HH", off, seg) for seg, off in relocs)
    return (header + rel).ljust(hdr_size, b"\0") + image


def link_files(objs: list[Path], output: Path, map_file: Path | None = None) -> LinkResult:
    modules = [read_obj(Path(o).read_bytes(), str(o)) for o in objs]
    res = link(modules)
    Path(output).write_bytes(res.exe)
    if map_file is not None:
        Path(map_file).write_text(res.map_text(), encoding="utf-8")
    return res


def describe_obj(mod: ObjModule) -> str:
    """Resumo de um objeto OMF (asmdbg link --info)."""
    out = [f"modulo: {mod.name or Path(mod.path).name}"]
    comb = {0: "private", 2: "public", 4: "public", 7: "public", 5: "stack", 6: "common"}
    out.append("segmentos:")
    for k, sd in enumerate(mod.segs[1:], 1):
        out.append(f"  {k}. {sd.name:<16} classe={sd.cls or '-':<10} {comb.get(sd.combine, sd.combine)!s:<8} "
                   f"align={sd.align:<4} {sd.length} bytes{' use32' if sd.use32 else ''}")
    for gname, members in mod.groups[1:]:
        out.append(f"grupo {gname}: " + ", ".join(mod.segs[m].name for m in members))
    if mod.pubs:
        out.append("publicos:")
        for name, (_grp, si, off) in sorted(mod.pubs.items()):
            out.append(f"  {name:<24} {mod.segs[si].name if si else '(absoluto)'}:{off:04X}")
    commons = {n for n, _sz in mod.comdefs}
    ext = [e for e in mod.exts[1:] if e and e not in commons]
    if ext:
        out.append("externos: " + ", ".join(ext))
    if mod.comdefs:
        out.append("comuns: " + ", ".join(f"{n} ({sz} bytes)" for n, sz in mod.comdefs))
    out.append(f"dados: {sum(len(c) for _s, _o, c in mod.data)} bytes em {len(mod.data)} registros; "
               f"{len(mod.fixups)} correcoes")
    out.append("ponto de entrada (..start): " + ("sim" if mod.start is not None else "nao"))
    return "\n".join(out)


def describe_mz(data: bytes) -> str:
    """Resumo de um programa MZ (asmdbg link --info)."""
    h = parse_mz(data)
    hdr = h["cparhdr"] * 16
    lines = [f"programa MZ: {len(data)} bytes; cabecalho {hdr} bytes; imagem {h['size'] - hdr} bytes",
             f"entrada CS:IP = {h['cs']:04X}:{h['ip']:04X} (relativo ao segmento de carga)",
             f"pilha SS:SP = {h['ss']:04X}:{h['sp']:04X}",
             f"memoria extra: minima {h['minalloc'] * 16} bytes, maxima "
             + ("toda a livre" if h["maxalloc"] == 0xFFFF else f"{h['maxalloc'] * 16} bytes"),
             f"relocacoes: {h['crlc']}"]
    for seg, off in h["relocs"]:
        lines.append(f"  {seg:04X}:{off:04X}")
    return "\n".join(lines)


def parse_mz(data: bytes) -> dict:
    """Campos do cabecalho MZ (e_cblp...e_lfarlc) e a lista de relocacoes (segmento, offset)."""
    if len(data) < 0x1C or data[:2] not in (b"MZ", b"ZM"):
        raise OmfError("nao e um programa .EXE (cabecalho MZ ausente)")
    names = ("cblp", "cp", "crlc", "cparhdr", "minalloc", "maxalloc", "ss", "sp", "csum", "ip", "cs", "lfarlc")
    h = dict(zip(names, struct.unpack_from("<12H", data, 2)))
    size = h["cp"] * 512 - ((512 - h["cblp"]) if h["cblp"] else 0)
    h["size"] = min(size, len(data))
    h["relocs"] = [struct.unpack_from("<HH", data, h["lfarlc"] + 4 * k)[::-1] for k in range(h["crlc"])]
    return h
