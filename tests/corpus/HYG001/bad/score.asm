; HYG001 - score.asm exporta ScoreValueOutput.
bits 64
default rel

global ScoreValueOutput

section .bss
    ScoreValueOutput resq 1
