/*
 * dos/omf.h — the linker of DOS .EXE programs: reads the OMF objects of `nasm -f obj` and
 * links them into an MZ program, with no external linker.
 *
 * It reads the subset of OMF that NASM writes: THEADR, COMENT, LNAMES, SEGDEF, GRPDEF,
 * EXTDEF, PUBDEF, LEDATA, LIDATA, FIXUPP (with THREAD) and MODEND, in their 16- and 32-bit
 * forms, and COMDEF (common variables), which become a BSS segment of their own.
 *
 * As the Microsoft LINK does:
 * - segments with the same name and class and a public or stack combination are joined,
 *   each contribution at its own SEGDEF's alignment; a common combination overlaps; a
 *   private one stays separate;
 * - the image is ordered by class, in the order classes first appear, with stack and BSS
 *   segments last; within a class, segments keep their order;
 * - a segment's frame is the paragraph where it starts; a group's frame is that of its
 *   first segment in the image;
 * - fixups add to what LEDATA holds (NASM writes the displacement there); a segment base
 *   becomes a relocation in the MZ header;
 * - the stack is the first segment with the stack combination (SS:SP at its end), and the
 *   entry point is the MODEND with a start address (`..start` in NASM).
 *
 * The link result also maps where each object's segments landed and where the public
 * symbols are, which the debugger's address <-> line map uses. Error and warning messages
 * are in Portuguese, as the user sees them.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* ------------------------------------------------------------------ objects */

typedef struct {
    Str name;
    Str class_name;
    uint32_t align;             /* bytes: 1, 2, 4, 16, 256 or 4096 */
    uint8_t combine;            /* 0 private, 2/4/7 public, 5 stack, 6 common */
    uint64_t length;
    bool use32;
} DosOmfSegment;

/* A fixup's frame or target: method (segment, group, external...) and index. */
typedef struct {
    uint8_t method;
    uint16_t index;
} DosOmfReference;

typedef struct {
    uint64_t data_offset;       /* of the LEDATA/LIDATA record within its segment */
    uint16_t location_offset;   /* of the fixup within that record's data */
    uint8_t location;           /* 0 low byte, 1/5 offset16, 2 base, 3 ptr16:16, 4 high byte,
                                   9/13 offset32 */
    bool segment_relative;      /* or relative to itself (a near jump or call) */
    DosOmfReference frame;
    DosOmfReference target;
    int64_t displacement;
    uint16_t segment;           /* SEGDEF index of the data */
} DosOmfFixup;

typedef struct {
    Str name;
    uint16_t group;             /* GRPDEF index, 0 = none */
    uint16_t segment;           /* SEGDEF index, 0 = absolute */
    uint64_t offset;
} DosOmfPublic;

typedef struct {
    uint16_t segment;
    uint64_t offset;
    Str bytes;
} DosOmfData;

typedef struct {
    Str name;
    Vec members;                /* uint16_t SEGDEF indexes */
} DosOmfGroup;

typedef struct {
    Str name;
    uint64_t size;
} DosOmfCommon;

/* One object. The lists that OMF indexes from 1 have an unused entry 0. */
typedef struct {
    Str path;
    Str name;                   /* from THEADR */
    Vec lnames;                 /* Str */
    Vec segments;               /* DosOmfSegment */
    Vec groups;                 /* DosOmfGroup */
    Vec externs;                /* Str (common variables included) */
    Vec publics;                /* DosOmfPublic, in the order first defined */
    Vec data;                   /* DosOmfData */
    Vec fixups;                 /* DosOmfFixup */
    Vec commons;                /* DosOmfCommon */
    bool has_start;
    DosOmfReference start_frame;
    DosOmfReference start_target;
    int64_t start_displacement;
} DosOmfModule;

/* Reads an object; `path` names it in messages. Everything lives in `arena`. */
[[nodiscard]] bool dos_omf_read(Arena *arena, const uint8_t *data, size_t length, Str path,
                                DosOmfModule *module, Error *error);

/* A summary of an object, for `asmdbg link --info`. */
Str dos_omf_describe(Arena *arena, const DosOmfModule *module);

/* ------------------------------------------------------------------ linking */

typedef struct {
    Str name;
    Str class_name;
    uint8_t combine;
    uint32_t align;
    uint64_t start;             /* linear, from the start of the loaded image */
    uint64_t size;
    bool use32;
} DosOmfOutputSegment;

/* Where one object's segment landed. */
typedef struct {
    int module;
    Str segment;
    uint64_t linear;
} DosOmfContribution;

/* A public symbol (or common variable): frame relative to the image, and offset in it. */
typedef struct {
    Str name;
    uint64_t frame;
    int64_t offset;
} DosOmfSymbol;

typedef struct {
    Str name;                   /* in capitals, as groups are matched */
    uint64_t frame;
} DosOmfGroupFrame;

typedef struct {
    Str exe;                    /* the MZ program */
    Vec segments;               /* DosOmfOutputSegment, in image order */
    Vec contributions;          /* DosOmfContribution */
    Vec publics;                /* DosOmfSymbol */
    uint64_t entry_cs;          /* relative to the image */
    int64_t entry_ip;
    uint64_t stack_ss;
    int64_t stack_sp;
    Vec relocations;            /* DosMzRelocation */
    uint64_t image_size;
    Vec warnings;               /* Str */
    Vec groups;                 /* DosOmfGroupFrame */
} DosOmfLink;

[[nodiscard]] bool dos_omf_link(Arena *arena, const DosOmfModule *modules, int module_count,
                                DosOmfLink *link, Error *error);

/* The .map text: segments, groups, public symbols by address, entry point and stack. */
Str dos_omf_map_text(Arena *arena, const DosOmfLink *link);

/* Reads the objects, links them, and writes the program (and the map, unless `map_path` is
   empty). */
[[nodiscard]] bool dos_omf_link_files(Arena *arena, const Str *objects, int object_count,
                                      Str output, Str map_path, DosOmfLink *link, Error *error);
