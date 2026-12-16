/*
 * analysis/c_compiler.h — the project's C sources, checked by gcc itself (phase C10a).
 *
 * asmdbg's rules read assembly. For the C of a project, the compiler that builds it judges
 * better than a second parser would: each C source is compiled once more, with the build's
 * own flags (from compile_commands.json) plus -Wall -Wextra -fanalyzer, into a temporary
 * folder, and what gcc prints becomes findings:
 *   CC001  a compiler warning; the gcc option (-Wunused-variable) is the finding's subject,
 *          so [suppress] can name it;
 *   CC002  a problem found by gcc's static analyzer (-Wanalyzer-*): leak, use after free,
 *          NULL dereference, overflow, uninitialized value; the places of its path of events
 *          become the related places;
 *   CC003  an error: the source does not compile.
 * Only places inside the project folder count: the headers of libraries and of the build
 * folder are not the project's to fix.
 *
 * A source the build does not list is compiled with [c_include_dirs] only. When that misses
 * a header (of a library the build would find), the source is left out instead of being
 * reported as broken.
 *
 * Compiling takes a fraction of a second per source and the UI checks while the user types,
 * so the server keeps a cache: a source is compiled again only when its text, its flags or
 * one of the files it includes changed.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/project.h"
#include "base/arena.h"
#include "base/map.h"

typedef struct {
    Arena arena;
    Map entries;                /* lowercase source path -> the last compilation of it */
    size_t stored;              /* compilations stored since the arena was last emptied */
} CCompilerCache;

void c_compiler_cache_init(CCompilerCache *cache);
void c_compiler_cache_free(CCompilerCache *cache);

typedef struct {
    Str gcc;                    /* asmdbg's gcc; empty: the C sources are not checked */
    CCompilerCache *cache;      /* nullptr: compile every time */
} CCompiler;

/* gcc's findings on Project.c_sources, read through Project.overlay (the editor texts). */
FindingList c_compiler_check(Arena *arena, const Project *project, const CCompiler *compiler);
