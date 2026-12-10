"""Emulador 8086 nativo do asmdbg para depurar programas DOS .COM de 16 bits.

- ``cpu``: processador 8086/80186 em modo real.
- ``machine``: memoria de 1 MiB, carga do .COM (PSP), BIOS/DOS (INT 10h/16h/1Ah/20h/21h),
  tela de texto em B800, teclado, timer e o laco de execucao com breakpoints.
- ``srcmap``: endereco <-> linha do .asm a partir da listagem do NASM (-f bin).
"""
