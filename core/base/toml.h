/*
 * base/toml.h — reading TOML configuration files (TOML 1.0).
 *
 * asmdbg.toml, .asmdbg/suppress.toml, .asmdbg/run.toml and the corpus case files are TOML.
 * The document becomes a Value tree: tables are objects (keys in document order), arrays of
 * tables are arrays of objects, and strings, integers, floats and booleans map one to one.
 *
 * Dates and times are not supported (no asmdbg file uses them) and are reported as an
 * error. The parser rejects repeated keys and tables defined twice, like Python's tomllib,
 * but does not enforce every rule of the specification; for example, it lets a dotted key
 * add to a table that was written inline.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/value.h"

/* Parses a whole TOML document into an object taken from `arena`. Errors say the line:
   "line 12: duplicate key 'sources'". */
[[nodiscard]] bool toml_parse(Arena *arena, Str text, Value **result, Error *error);
