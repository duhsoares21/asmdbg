"""P1: ferramentas de build e depuracao (MinGW-w64 GCC + binutils + GDB, CMake, Ninja, NASM).

Provedor unico: as proprias do asmdbg (baixadas na primeira vez, versao e SHA256 fixos, em
%LOCALAPPDATA%\\asmdbg\\toolchain) ou as do CLion (opcao, so se o CLion for encontrado; o NASM vem
do asmdbg porque o CLion nao traz).
"""

from asmdbg.toolchain.packages import PACKAGES, Package, ToolchainError, install, is_installed, toolchain_dir
from asmdbg.toolchain.toolset import TOOLS, Toolset, find_clion, get_provider, resolve, set_provider

__all__ = ["PACKAGES", "Package", "ToolchainError", "install", "is_installed", "toolchain_dir", "TOOLS", "Toolset",
           "find_clion", "get_provider", "resolve", "set_provider"]
