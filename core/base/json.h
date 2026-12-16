/*
 * base/json.h — reading and writing JSON (RFC 8259).
 *
 * JSON is the protocol between the core and the UI: one request per line in, one answer or
 * event per line out. The writer produces exactly the text Python's
 * json.dumps(value, ensure_ascii=False) produces, spacing and number format included, so
 * the C version's output can be compared byte for byte with the Python version's.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/value.h"

/* Parses one JSON document; the tree and its strings are taken from `arena`. Errors say
   the line and column: "line 1, column 9: expected ':' after an object key". */
[[nodiscard]] bool json_parse(Arena *arena, Str text, Value **result, Error *error);

/* Appends `value` as JSON. With `indent` 0 everything stays on one line, separated by ", "
   and ": " (json.dumps's default); otherwise each item goes on its own line, indented by
   `indent` spaces per level (json.dumps with indent=). */
void json_write(StrBuilder *builder, const Value *value, int indent);

/* Appends `value` as JSON with no space at all: "," and ":" between items, as json.dumps
   with separators=(",", ":") (how the documentation index stores its pages). */
void json_write_compact(StrBuilder *builder, const Value *value);
