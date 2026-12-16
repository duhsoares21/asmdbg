/*
 * docs/text.h — the few operations on text that the importers take from Python's str.
 *
 * The documentation importers were written in Python, where str.strip(), str.split() and the
 * regular expression \s treat every Unicode white space character as a space: the en space
 * (U+2002) between a section number and its title in the NASM manual, the no-break space of
 * the HTML pages. The C importers must cut and join the text at the same places to produce
 * the same pages, so these functions work on code points of UTF-8 text with Python's set of
 * white space (str.isspace), not on ASCII bytes as base/str does.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"

/* Whether `code` is white space for Python's str.isspace() and the regular expression \s. */
bool docs_text_is_space(uint32_t code);

/* The length in bytes of the white space character at `at`, or 0 when there is none (also
   at or past the end of the text). */
size_t docs_text_space_length(Str text, size_t at);

/* The text without white space at the start, at the end, or both (str.lstrip, rstrip, strip). */
Str docs_text_lstrip(Str text);
Str docs_text_rstrip(Str text);
Str docs_text_strip(Str text);

/* Every run of white space replaced by `replacement` (re.sub(r"\s+", replacement, text)). The
   result lives in `arena`, or is `text` itself when nothing changes. */
Str docs_text_replace_spaces(Arena *arena, Str text, Str replacement);

/* Every occurrence of `old` replaced by `new` (str.replace). */
Str docs_text_replace(Arena *arena, Str text, Str old, Str new);

/* The text without HTML tags, as re.sub(r"<[^>]+>", "", text): a '<', at least one character
   and the next '>' go; a '<' with no '>' after it stays. Character references stay. */
Str docs_text_strip_tags(Arena *arena, Str text);

/* Whether the text is empty or only white space (Python's `not text.strip()`). */
bool docs_text_is_blank(Str text);
