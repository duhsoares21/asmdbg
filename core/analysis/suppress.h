/*
 * analysis/suppress.h — the [suppress] table: findings the user chose not to see.
 *
 * Each entry is "file:target" = "ID" (or "ID1,ID2"):
 *   file    the finding's file, relative to the project root; a glob ("*game.asm") works;
 *   target  '*', a line number, the finding's function, or its subject (a register, extern,
 *           label or symbol; when a finding groups several, like ABI001 "rsi,rdi", one of
 *           them is enough).
 *
 * An entry with an unknown ID, or a key without ':', would suppress nothing without anyone
 * noticing, so the analysis refuses to run with one.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/project.h"
#include "base/error.h"

/* Fails, naming the entry, when a key has no ':' or an ID is not a rule. */
[[nodiscard]] bool suppress_validate(const Project *project, Error *error);

/* The key of the entry that suppresses `finding`, or empty when none does. */
Str suppress_key_for(const Project *project, const Finding *finding);
