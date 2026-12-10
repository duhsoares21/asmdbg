"""Modelos de convencao de chamada x86-64 (System V e Win64)."""

from __future__ import annotations

from dataclasses import dataclass

XMM = tuple(f"xmm{i}" for i in range(16))


@dataclass(frozen=True)
class Abi:
    name: str
    int_args: tuple[str, ...]
    float_args: tuple[str, ...]
    positional: bool  # Win64: o i-esimo argumento usa a i-esima posicao (int OU xmm)
    caller_saved: frozenset[str]
    callee_saved: frozenset[str]
    shadow: int

    def arg_registers(self, kinds: list[str]) -> list[str | None]:
        """Registrador de cada argumento (kinds: 'int' | 'float'); None = passa na pilha."""
        out: list[str | None] = []
        ni = nf = 0
        for k, kind in enumerate(kinds):
            if self.positional:
                regs = self.float_args if kind == "float" else self.int_args
                out.append(regs[k] if k < len(regs) else None)
            elif kind == "float":
                out.append(self.float_args[nf] if nf < len(self.float_args) else None)
                nf += 1
            else:
                out.append(self.int_args[ni] if ni < len(self.int_args) else None)
                ni += 1
        return out


SYSV = Abi(
    "sysv",
    ("rdi", "rsi", "rdx", "rcx", "r8", "r9"),
    XMM[:8],
    False,
    frozenset({"rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", *XMM}),
    frozenset({"rbx", "rbp", "r12", "r13", "r14", "r15"}),
    0,
)

WIN64 = Abi(
    "win64",
    ("rcx", "rdx", "r8", "r9"),
    XMM[:4],
    True,
    frozenset({"rax", "rcx", "rdx", "r8", "r9", "r10", "r11", *XMM[:6]}),
    frozenset({"rbx", "rbp", "rdi", "rsi", "r12", "r13", "r14", "r15", *XMM[6:]}),
    32,
)

ABIS = {"sysv": SYSV, "win64": WIN64}
RETURN_REGS = frozenset({"rax", "xmm0"})
