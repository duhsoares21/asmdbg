/*
 * gdb/variables.h — the C variables of a frame and what is inside them (phase C10b).
 *
 * A frame's arguments and locals come from -stack-list-variables, asked twice: gdb gives the
 * types and the whole values of structs and arrays only in different modes. What is inside one
 * expression comes from a gdb variable object: its children (fields, elements, or the object a
 * pointer points to), each with the C expression that names it, so the UI opens a child by
 * asking again with that expression. Members of an anonymous struct or union are listed in its
 * place, as C names them (`a.i`, not `a.<anonymous union>.i`).
 *
 * The same answer is the typed memory view: the address and size of each child, its offset in
 * the block shown, and the block's bytes. For a pointer to an object the block is the object
 * pointed to (that is what one wants to see there); for anything else, the expression's own
 * bytes.
 *
 * Frames are gdb's levels (only the frames gdb itself listed: GdbFrame.is_from_gdb). The frame
 * is selected for the questions and frame 0 is selected again after them, as the rest of the
 * session expects. Strings live in the caller's arena.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "gdb/session.h"

/* Longer values (big structs and arrays) are cut there and end in "...". */
constexpr size_t GDB_VARIABLE_VALUE_LIMIT = 500;

/* The block of a view is read up to this many bytes. */
constexpr size_t GDB_VARIABLE_BLOCK_LIMIT = 4096;

typedef struct {
    Str name;
    Str expression;             /* what names it in C: "local", "(local).pos"; empty: unknown */
    Str type;
    Str value;                  /* gdb's text */
    bool is_argument;
    bool can_expand;            /* struct, union, array, or a non-null pointer to an object */
    bool has_address;
    uint64_t address;
    bool has_size;
    uint64_t size;
    bool has_offset;
    uint64_t offset;            /* inside the parent view's block */
} GdbVariable;

typedef struct {
    GdbVariable variable;
    bool has_block;
    uint64_t block_address;
    Str block;                  /* the bytes, at most GDB_VARIABLE_BLOCK_LIMIT */
    Vec children;               /* GdbVariable */
    size_t total;               /* the children gdb counts */
    bool has_more;              /* children after first + count */
} GdbVariableView;

/* The arguments and locals of frame `level` (GdbVariable, arguments first, as gdb lists them).
   Fails with gdb's message when the frame has no debugging information. */
[[nodiscard]] bool gdb_frame_variables(GdbSession *session, Arena *arena, int level,
                                       Vec *variables, Error *error);

/* `expression` evaluated in frame `level`, with its children first .. first + count - 1.
   Fails with gdb's message when gdb cannot type the expression (an asm label has no C type). */
[[nodiscard]] bool gdb_variable_view(GdbSession *session, Arena *arena, int level,
                                     Str expression, size_t first, size_t count,
                                     GdbVariableView *view, Error *error);
