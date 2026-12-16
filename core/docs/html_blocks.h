/*
 * docs/html_blocks.h — simple HTML into blocks of the page model.
 *
 * For sources whose pages are plain HTML (the NASM manual): paragraphs, headings, lists,
 * tables, <pre> code and the inline formats (code, emphasis, bold, links) become blocks and
 * spans (docs/source_page.h); navigation, scripts and styles are dropped. It is the
 * HtmlBlocks class of asmdbg/docs/model.py, rule for rule, including how it treats HTML that
 * is not well formed (text loose inside a list, a list never closed), because the pages it
 * produced are the reference.
 *
 * The importer adapts three things through hooks: what a link points to, what a heading
 * becomes, and the language of a code block.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/source_page.h"

typedef struct {
    void *context;
    /* The target of an href in the page model; empty for none. Without it, the href itself. */
    Str (*link)(void *context, Arena *arena, Str href);
    /* What a heading of HTML level `level` (1-6) with anchor `id` and these spans becomes; nullptr
       drops it. Without it, a heading block of that level. */
    DocsBlock *(*heading)(void *context, Arena *arena, int level, Str id, Vec spans);
    /* The language of a <pre> block. Without it, "text". */
    Str (*code_language)(void *context, Str text);
} DocsHtmlBlocksHooks;

/* The blocks of `html` (DocsBlock *), in `arena`. `hooks` may be nullptr. */
Vec docs_html_blocks(Arena *arena, Str html, const DocsHtmlBlocksHooks *hooks);
