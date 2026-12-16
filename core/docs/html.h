/*
 * docs/html.h — reading HTML: character references, tokens and a tree of elements.
 *
 * The NASM manual and cppreference arrive as HTML pages. The Python importers read them with
 * html.parser.HTMLParser (convert_charrefs=True) and html.unescape, and the pages they built
 * are what the C importers must reproduce, so this reader follows HTMLParser's rules rather
 * than the full HTML5 tree construction: tags and text in the order they appear, names in
 * lower case, character references replaced in text and attribute values, comments,
 * declarations and processing instructions dropped, and the contents of <script>, <style> and
 * the like kept as raw text. Nothing is closed or reopened implicitly; the tree built on top
 * (docs_html_tree) only knows the void elements and closes an element at its end tag.
 *
 * Everything returned lives in the arena passed in; tag names and text may point into the
 * HTML given, which must outlive them.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

/* The text with its character references replaced, as html.unescape: "&amp;", "&#38;",
   "&#x26;", the legacy names that work without ';' ("&amp" too), and the numeric references
   HTML5 maps elsewhere (&#128; is the euro sign). `text` itself when it has no '&'. */
Str docs_html_unescape(Arena *arena, Str text);

typedef enum : uint8_t {
    DOCS_HTML_START,            /* <p class="x"> */
    DOCS_HTML_END,              /* </p> */
    DOCS_HTML_EMPTY,            /* <br/>: written as a start and end tag in one */
    DOCS_HTML_TEXT,
} DocsHtmlTokenKind;

typedef struct {
    Str name;                   /* lower case */
    Str value;                  /* references replaced; empty when the attribute has none */
} DocsHtmlAttribute;

typedef struct {
    DocsHtmlTokenKind kind;
    Str text;                   /* the tag name in lower case, or the text */
    Vec attributes;             /* DocsHtmlAttribute, in order; tags only */
} DocsHtmlToken;

/* The tokens of `html`, in order (DocsHtmlToken). Text between two tags is one token, except
   that a '<' that starts no tag comes as a token of its own. */
Vec docs_html_tokens(Arena *arena, Str html);

/* The value of the attribute `name` of a tag token; empty when it has none. When the
   attribute is repeated, the last one counts (Python's dict(attrs)). */
Str docs_html_attribute(const Vec *attributes, Str name);

typedef struct DocsHtmlNode DocsHtmlNode;

struct DocsHtmlNode {
    bool is_text;
    Str tag;                    /* elements: the name, "root" for the root */
    Str text;                   /* text nodes */
    Vec attributes;             /* DocsHtmlAttribute */
    Vec children;               /* DocsHtmlNode *, in order */
    DocsHtmlNode *parent;       /* nullptr for the root */
};

/* The page as a tree under a "root" element. A start tag opens an element unless it is void
   (br, img, hr...); an end tag closes the nearest open element of that name and everything
   inside it, and is ignored when no such element is open. */
DocsHtmlNode *docs_html_tree(Arena *arena, Str html);

/* An attribute of an element node (docs_html_attribute). */
Str docs_html_node_attribute(const DocsHtmlNode *node, Str name);

/* Whether the class attribute of an element lists `name`. */
bool docs_html_node_has_class(const DocsHtmlNode *node, Str name);

/* The child at `index` of an element. */
DocsHtmlNode *docs_html_node_child(const DocsHtmlNode *node, size_t index);

/* Whether a node is the element `tag`, or has the id `id`. */
bool docs_html_node_is(const DocsHtmlNode *node, Str tag);
bool docs_html_node_has_id(const DocsHtmlNode *node, Str id);

/* All the text below a node, a <br> counting as "\n". */
Str docs_html_node_text(Arena *arena, const DocsHtmlNode *node);

/* A question asked of each element when searching below a node, such as docs_html_node_is
   (`what` a tag), docs_html_node_has_class or docs_html_node_has_id. */
typedef bool (*DocsHtmlTest)(const DocsHtmlNode *node, Str what);

/* The first element below `node` (not itself), in document order, that passes `test`; or
   nullptr. */
DocsHtmlNode *docs_html_find_first(const DocsHtmlNode *node, DocsHtmlTest test, Str what);

/* Every element below `node` that passes `test`, in document order, appended to `found`
   (DocsHtmlNode *). */
void docs_html_find_all(const DocsHtmlNode *node, DocsHtmlTest test, Str what, Vec *found);
