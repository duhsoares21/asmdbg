/*
 * nasm/keywords.h — the words that give a line of NASM its meaning: instruction mnemonics,
 * prefixes, data and reservation keywords, size keywords and assembler directives.
 *
 * The parser decides what a line is by its first word, so a word missing here makes a valid
 * line "unknown". The mnemonic list covers general purpose, x87, SSE up to 4.2, AES, SHA,
 * AVX/AVX2 and FMA; families with a regular shape (jcc, setcc, cmovcc, the SSE arithmetic
 * forms, the v-prefixed AVX forms) are generated from their parts, like the Intel manual
 * describes them, rather than listed one by one.
 */
#pragma once

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"

typedef struct {
    Map mnemonics;              /* lower-case mnemonic -> itself (the value is unused) */
} NasmKeywords;

/* Builds the mnemonic set in `arena`. */
void nasm_keywords_init(NasmKeywords *keywords, Arena *arena);

/* All of these take a lower-case word. */
bool nasm_is_mnemonic(const NasmKeywords *keywords, Str word);
bool nasm_is_prefix(Str word);              /* lock, rep, o16, a32, rex, vex... */
bool nasm_is_directive_word(Str word);      /* section, global, bits, default... */

/* Bytes per item: db 1, dw 2, dd 4, dq 8, dt 10, do 16, dy 32, dz 64; 0 for other words. */
int nasm_data_size(Str word);

/* Bytes per item: resb 1 ... resz 64; 0 for other words. */
int nasm_reserve_size(Str word);

/* byte 1, word 2, dword 4, qword 8, tword 10, oword 16, yword 32, zword 64; 0 otherwise. */
int nasm_size_keyword(Str word);
