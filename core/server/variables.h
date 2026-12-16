/*
 * server/variables.h — the C variables of the stopped program (phase C10b): the arguments and
 * locals of a frame ("variables") and the inside of one expression ("variable"), which is also
 * the typed memory view (fields with offset, size and type, and the bytes of the block).
 *
 * Both need the program stopped in a gdb session; DOS programs have no C. Only frames gdb
 * itself listed have variables: the frames found by walking over asm functions without unwind
 * information (gdb/session) come with an empty list and a note saying why.
 *
 *     variables {frame?: 0}
 *         -> {frame, func, where, variables: [{name, expr, type, value, arg, expand}], note}
 *     variable {expr, frame?: 0, first?: 0, count?: 128}
 *         -> {expr, type, value, expand, addr, size, block: {addr, hex} | null,
 *             children: [{name, expr, type, value, expand, addr, size, offset}], total, more}
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/value.h"
#include "server/server.h"

bool variables_of_frame(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool variables_view(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
