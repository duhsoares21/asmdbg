"""Compatibilidade: leitor de objetos movido para asmdbg.frontend.objfile (F5)."""

from asmdbg.frontend.objfile import ABS, UND, ObjSymbols, assemble_symbols, read_coff, read_elf64  # noqa: F401
