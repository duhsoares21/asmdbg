/*
 * dos/srcmap.h — where the sections of a DOS program land, for its source map.
 *
 * The map itself (nasm/srcmap) holds each instruction line with its section and offset;
 * for a DOS program the sections are laid out the way the build does it:
 * - a .COM (nasm -f bin) gets `[map all]` at the end of the text; the map gives each
 *   section's start and each label's address, all relative to the PSP segment;
 * - an .EXE is linked by the same linker as the build (dos/omf): each object's segment lands
 *   where the link put it, in the image loaded at PSP + 10h.
 *
 * Addresses are linear (segment * 16 + offset), the same as the machine's breakpoints.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "dos/omf.h"
#include "nasm/srcmap.h"

/* From the `[map all]` file of `nasm -f bin`: each section's start, and each symbol's
   virtual address. A name listed twice keeps its first place and its last value. */
typedef struct {
    NasmAddressList sections;
    NasmAddressList symbols;
} DosNasmMap;

DosNasmMap dos_srcmap_parse_map(Arena *arena, Str text);

/* The layout of a .COM (unit 0) from its NASM map, loaded at `segment`. */
void dos_srcmap_set_com_layout(NasmSourceMap *map, const DosNasmMap *nasm_map, uint16_t segment);

/* The layout of an .EXE from its link: each object's segments and the public symbols, with
   the image loaded at `load_segment`. */
void dos_srcmap_set_exe_layout(NasmSourceMap *map, const DosOmfLink *link,
                               uint16_t load_segment);
