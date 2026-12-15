/*
 * analysis/report.h — findings written out: readable text, JSON, and SARIF 2.1.0.
 *
 * Text is what `asmdbg-core check` prints by default. JSON is the same list for tools, and
 * report_finding_value is how each finding travels in the protocol with the UI. SARIF is the
 * format code-scanning services read; every rule of the catalog goes in its rule list.
 *
 * The output is byte for byte the Python version's (same keys, order and indentation).
 * Texts live in `arena`.
 */
#pragma once

#include "analysis/finding.h"
#include "base/arena.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"

/* One finding as the protocol sends it: id, title, hint, severity, message, location,
   function, subject, chain, origin, related. */
Value *report_finding_value(Arena *arena, const Finding *finding);

/* `findings` holds Finding *. `version` is the asmdbg version the JSON and SARIF name. */
Str report_text(Arena *arena, const Vec *findings);
Str report_json(Arena *arena, const Vec *findings, Str version);
Str report_sarif(Arena *arena, const Vec *findings, Str version);
