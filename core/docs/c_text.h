/*
 * docs/c_text.h — the text of C declarations, as the call example generator reads it.
 *
 * The prototypes and type declarations of the documentation (docs/c_prototype.h,
 * docs/c_types.h) are read with the same few operations: comments and preprocessor lines
 * dropped, white space collapsed, lists cut at their top-level commas or semicolons, words
 * and identifiers found, and function pointer declarators recognized. They follow the regular
 * expressions of asmdbg/docs/callgen.py. Declarations are ASCII, so a word character is a
 * letter, a digit or '_' (bytes from 0x80 count too, as in base/str).
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

/* `code` with each comment replaced by one space. */
Str docs_c_strip_comments(Arena *arena, Str code);

/* `code` without its preprocessor lines (a line whose first character after white space is
   '#'). With `keeps_continued`, a line ending in '\' stays, as the type reader's expression
   did. */
Str docs_c_remove_directives(Arena *arena, Str code, bool keeps_continued);

/* " ".join(text.split()): runs of white space made one space, none at the ends. */
Str docs_c_collapse(Arena *arena, Str text);

/* The parts of `text` between top-level `separator`s (not inside (), [] or {}), stripped,
   empty ones dropped. A Vec of Str. */
Vec docs_c_split_top(Arena *arena, Str text, char separator);

/* Past the white space, the word characters, or the identifier ([A-Za-z_]\w*) at `at`; `at`
   itself when there is none. */
size_t docs_c_skip_spaces(Str text, size_t at);
size_t docs_c_skip_word(Str text, size_t at);
size_t docs_c_identifier_end(Str text, size_t at);

/* Whether a word starts at `at` (\b followed by a word character). */
bool docs_c_is_word_start(Str text, size_t at);

/* Whether `word` is one of `words`. */
bool docs_c_is_listed(const char *const *words, size_t count, Str word);

/* A function pointer declarator, "(SDLCALL *name)(...)", ending `text`: the last '(' where
   one starts, as the greedy "^(.*)\(" of the expressions. True with its name.
   `words_need_space` selects the typedef form, "( WORD WORD *name)", over the parameter's
   form, "( WORD *name)". */
bool docs_c_find_function_pointer(Str text, bool words_need_space, Str *name);
