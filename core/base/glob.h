/*
 * base/glob.h — shell-style patterns: "*_sysv", "SDL_*", a folder "src" with files "*.asm".
 *
 * The project settings use patterns in two ways. Names are matched against a pattern
 * (an [[abi_rule]] for "*_sysv", a [suppress] key, a known extern "SDL_*"), with the rules of
 * Python's fnmatch.fnmatchcase, which the Python version used:
 *
 *     *        any text, including none (and including slashes)
 *     ?        one character
 *     [abc]    one of the characters; [a-z] a range; [!abc] none of them
 *
 * A '[' with no closing ']' is an ordinary character. Characters are bytes: a pattern does
 * not know about UTF-8, and '?' matches one byte of a multi-byte character.
 *
 * Files are found from a pattern of folder and file names separated by slashes, each part
 * matched as above against the names in its folder, as pathlib's glob does on Windows: case
 * is ignored, and a part that is exactly "**" stands for any number of folders, none
 * included.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

/* Whether `text` matches `pattern` as a whole. */
bool glob_match(Str pattern, Str text, bool ignore_case);

/* Whether `text` has a character that makes it a pattern: '*', '?' or '['. */
bool glob_is_pattern(Str text);

/* The files and folders that `pattern` names, starting at `folder` (a pattern that is an
   absolute path ignores it). Each result is `folder` joined with the matching names, not
   resolved, in no particular order. */
Vec glob_files(Arena *arena, Str folder, Str pattern);              /* Str */

/* Sorts paths the way Python sorts Windows paths: part by part, ignoring case. */
void glob_sort_paths(Vec *paths);                                   /* Str */
