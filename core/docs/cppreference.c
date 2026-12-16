/*
 * docs/cppreference.c — the cppreference importer. See cppreference.h.
 *
 * Each page is parsed into a tree (docs_html_tree) in an arena of its own, freed once the
 * page is converted; everything the page keeps is built or copied into the caller's arena.
 * The content becomes blocks in docs/mediawiki; this file decides which pages are taken,
 * resolves their links (relative paths inside the archive, the site's address for pages not
 * taken), and gives each page its title, kind, parent and search terms. Python's regular
 * expressions over short strings (declarations, titles) became small scanning functions named
 * after what they find.
 */
#include "docs/cppreference.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "docs/html.h"
#include "docs/mediawiki.h"
#include "docs/source_page.h"
#include "docs/text.h"
#include "docs/zip.h"

static const char LIBRARY[] = "c";
static const char SITE[] = "https://en.cppreference.com/w/";
static const char LICENSE_NOTE[] = "cppreference.com, CC-BY-SA 3.0 / GFDL";

/* Index pages: their links give names to the pages they list, and they take none themselves. */
static bool is_index_page(Str id) {
    return str_equal(id, STR_LIT("c/index")) || str_equal(id, STR_LIT("c/symbol_index/macro"))
           || str_equal(id, STR_LIT("c/header"));
}

static bool is_identifier_start(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* ------------------------------------------------------------------ links */

typedef struct {
    Map *wanted;                /* page id -> its path in the archive, for every page taken */
} Site;

/* "reference/en/c/memory/malloc.html" -> "c/memory/malloc". */
static Str page_id_of(Str path) {
    static const char MARK[] = "reference/en/";
    size_t found;
    if (str_find(path, str_from_cstr(MARK), &found)) {
        path = str_slice(path, found + strlen(MARK), path.length);
    }
    return str_ends_with(path, STR_LIT(".html")) ? str_slice(path, 0, path.length - 5) : path;
}

static bool is_wanted(Str id) {
    return (str_equal(id, STR_LIT("c")) || str_starts_with(id, STR_LIT("c/")))
           && !str_starts_with(id, STR_LIT("c/experimental"));
}

/* posixpath.normpath of a relative or absolute path with '/'. */
static Str normalize_path(Arena *arena, Str path) {
    size_t leading = 0;
    while (leading < path.length && path.data[leading] == '/') {
        leading += 1;
    }
    Vec parts;
    vec_init(&parts, arena, sizeof(Str));
    size_t begin = leading;
    for (size_t at = leading; at <= path.length; at++) {
        if (at < path.length && path.data[at] != '/') {
            continue;
        }
        Str part = str_slice(path, begin, at);
        begin = at + 1;
        if (part.length == 0 || str_equal(part, STR_LIT("."))) {
            continue;
        }
        bool can_go_up = parts.count > 0
                         && !str_equal(*(Str *)vec_at(&parts, parts.count - 1), STR_LIT(".."));
        if (str_equal(part, STR_LIT(".."))) {
            if (can_go_up) {
                parts.count -= 1;
                continue;
            }
            if (leading > 0) {
                continue;       /* above the root of an absolute path */
            }
        }
        *(Str *)vec_push(&parts) = part;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    Str root = leading == 2 ? STR_LIT("//") : leading > 0 ? STR_LIT("/") : STR_LIT("");
    str_builder_append(&out, root);
    for (size_t i = 0; i < parts.count; i++) {
        if (i > 0) {
            str_builder_append_char(&out, '/');
        }
        str_builder_append(&out, *(Str *)vec_at(&parts, i));
    }
    Str result = str_builder_result(&out);
    return result.length > 0 ? result : STR_LIT(".");
}

static Str folder_of(Str path) {
    for (size_t at = path.length; at > 0; at--) {
        if (path.data[at - 1] == '/') {
            Str folder = str_slice(path, 0, at);
            while (folder.length > 1 && folder.data[folder.length - 1] == '/') {
                folder.length -= 1;
            }
            return folder;
        }
    }
    return STR_LIT("");
}

static Str with_anchor(Arena *arena, Str target, Str anchor) {
    return anchor.length > 0 ? str_format(arena, "%.*s#%.*s", STR_PRINT(target), STR_PRINT(anchor))
                             : str_copy(arena, target);
}

/* An href of the page at `page_path` in the model: a page taken ("c/memory/malloc#Example"),
   the site's address for a page of the archive not taken, a web address as it is, or empty
   (cppref.py's make_link). The result lives in `arena`. */
static Str site_link(const Site *site, Arena *arena, Str page_path, Str href) {
    if (str_starts_with(href, STR_LIT("http://")) || str_starts_with(href, STR_LIT("https://"))) {
        return str_copy(arena, href);
    }
    if (str_starts_with(href, STR_LIT("#"))) {
        Str own = page_id_of(page_path);
        return href.length > 1 ? str_format(arena, "%.*s%.*s", STR_PRINT(own), STR_PRINT(href))
                               : STR_LIT("");
    }
    size_t found;
    Str first_part = str_find(href, STR_LIT("/"), &found) ? str_slice(href, 0, found) : href;
    if (str_find(first_part, STR_LIT(":"), &found)
        || str_find(href, STR_LIT("index.php"), &found)) {
        return STR_LIT("");
    }
    Str target = href;
    Str anchor = STR_LIT("");
    if (str_find(href, STR_LIT("#"), &found)) {
        target = str_slice(href, 0, found);
        anchor = str_slice(href, found + 1, href.length);
    }
    Str folder = folder_of(page_path);
    const char *slash = str_ends_with(folder, STR_LIT("/")) ? "" : "/";
    Str joined = str_starts_with(target, STR_LIT("/")) || folder.length == 0
                     ? target
                     : str_format(arena, "%.*s%s%.*s", STR_PRINT(folder), slash, STR_PRINT(target));
    Str full = normalize_path(arena, joined);
    Str id = page_id_of(full);
    if (map_get(site->wanted, id) != nullptr) {
        return with_anchor(arena, id, anchor);
    }
    if (str_starts_with(full, STR_LIT("reference/en/")) && str_ends_with(full, STR_LIT(".html"))) {
        return with_anchor(arena, str_format(arena, "%s%.*s", SITE, STR_PRINT(id)), anchor);
    }
    return STR_LIT("");
}

/* ------------------------------------------------------------------ the page being read */

typedef struct {
    Arena *arena;               /* what the page keeps */
    Arena *scratch;             /* the tree and passing text, freed after the page */
    const Site *site;
    Str page_path;              /* "reference/en/c/memory/malloc.html" */
    DocsMediawiki wiki;
} Reader;

static Str reader_link(void *context, Arena *arena, Str href) {
    const Reader *reader = context;
    return site_link(reader->site, arena, reader->page_path, href);
}

static bool is_link(const DocsHtmlNode *node, [[maybe_unused]] Str what) {
    return docs_html_node_is(node, STR_LIT("a"))
           && docs_html_node_attribute(node, STR_LIT("href")).length > 0;
}

/* The text below a node with a space between the lines of a t-lines element and in place of
   <br> (cppref.py's _words), so names stacked one per line stay apart. */
static void append_words(StrBuilder *out, const DocsHtmlNode *node) {
    if (node->is_text) {
        str_builder_append(out, node->text);
        return;
    }
    if (docs_html_node_is(node, STR_LIT("br"))) {
        str_builder_append_char(out, ' ');
        return;
    }
    bool spaced = docs_html_node_has_class(node, STR_LIT("t-lines"));
    for (size_t i = 0; i < node->children.count; i++) {
        if (spaced && i > 0) {
            str_builder_append_char(out, ' ');
        }
        append_words(out, docs_html_node_child(node, i));
    }
}

static Str node_words(Arena *arena, const DocsHtmlNode *node) {
    StrBuilder out;
    str_builder_init(&out, arena);
    append_words(&out, node);
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ search terms */

/* "#include", "for", "# define": a word of a syntax line (^#?\s*[A-Za-z_]\w*$). */
static bool is_syntax_word(Str word) {
    size_t at = word.length > 0 && word.data[0] == '#' ? 1 : 0;
    size_t length;
    while (at < word.length && (length = docs_text_space_length(word, at)) > 0) {
        at += length;
    }
    if (at >= word.length || !is_identifier_start(word.data[at])) {
        return false;
    }
    at += 1;
    while (at < word.length && str_is_word_char(word.data[at])) {
        at += 1;
    }
    return at == word.length;
}


/* ^[A-Za-z_][A-Za-z0-9_]*$ */
static bool is_identifier(Str text) {
    if (text.length == 0 || !is_identifier_start(text.data[0])) {
        return false;
    }
    for (size_t i = 1; i < text.length; i++) {
        char c = text.data[i];
        if (!is_identifier_start(c) && !(c >= '0' && c <= '9')) {
            return false;
        }
    }
    return true;
}

static bool is_header_name_char(char c) {
    return str_is_word_char(c) || c == '/' || c == '.';
}

/* ^<[\w/.]+\.h>$ */
static bool is_header_name(Str text) {
    if (text.length < 5 || text.data[0] != '<' || !str_ends_with(text, STR_LIT(".h>"))) {
        return false;
    }
    for (size_t i = 1; i + 1 < text.length; i++) {
        if (!is_header_name_char(text.data[i])) {
            return false;
        }
    }
    return true;
}

static Str without_call_parentheses(Str word) {
    return str_ends_with(word, STR_LIT("()")) ? str_slice(word, 0, word.length - 2) : word;
}

static void add_keyword(Reader *reader, Vec *keywords, const char *prefix, Str term) {
    *(Str *)vec_push(keywords) = str_format(reader->arena, "%s%.*s", prefix,
                                            STR_PRINT(str_lower(reader->arena, term)));
}

/* Terms from a page title: "C keywords: for, while" -> the keywords; "<stdio.h>" -> the
   header with and without brackets; "malloc", "fopen, fopen_s" -> the names
   (_keywords_from_title). */
static void add_title_keywords(Reader *reader, Vec *keywords, Str title) {
    Str rest = STR_LIT("");
    if (str_starts_with(title, STR_LIT("C keywords: "))) {
        rest = str_slice(title, 12, title.length);
    } else if (str_starts_with(title, STR_LIT("C keyword: "))) {
        rest = str_slice(title, 11, title.length);
    }
    if (rest.length > 0) {
        size_t begin = 0;
        for (size_t at = 0; at <= rest.length; at++) {
            if (at == rest.length || rest.data[at] == ',') {
                Str word = docs_text_strip(str_slice(rest, begin, at));
                if (word.length > 0) {
                    add_keyword(reader, keywords, "!", word);
                }
                begin = at + 1;
            }
        }
        return;
    }
    for (size_t at = 0; at < title.length; at++) {
        if (title.data[at] != '<') {
            continue;
        }
        size_t end = at + 1;
        while (end < title.length && is_header_name_char(title.data[end])) {
            end += 1;
        }
        if (end < title.length && title.data[end] == '>' && end - at - 1 > 2
            && str_ends_with(str_slice(title, at + 1, end), STR_LIT(".h"))) {
            Str header = str_slice(title, at + 1, end);
            add_keyword(reader, keywords, "!", header);
            Str closed = str_format(reader->arena, "%.*s>", STR_PRINT(header));
            add_keyword(reader, keywords, "!<", closed);
            return;
        }
    }
    size_t begin = 0;
    for (size_t at = 0; at <= title.length; at++) {
        if (at == title.length || title.data[at] == ',') {
            Str word = without_call_parentheses(docs_text_strip(str_slice(title, begin, at)));
            if (is_identifier(word)) {
                add_keyword(reader, keywords, "!", word);
            }
            begin = at + 1;
        }
    }
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while (at < text.length && (length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

static size_t word_end(Str text, size_t at) {
    while (at < text.length && str_is_word_char(text.data[at])) {
        at += 1;
    }
    return at;
}

/* From `at`: an identifier, then only white space, an optional ';' or '{', and white space
   to the end ([A-Za-z_]\w*\s*[;{]?\s*$). The identifier, or empty. */
static Str final_identifier(Str text, size_t at) {
    if (at >= text.length || !is_identifier_start(text.data[at])
        || !str_is_word_boundary(text, at)) {
        return STR_LIT("");
    }
    size_t end = word_end(text, at);
    size_t p = skip_spaces(text, end);
    if (p < text.length && (text.data[p] == ';' || text.data[p] == '{')) {
        p = skip_spaces(text, p + 1);
    }
    return p == text.length ? str_slice(text, at, end) : STR_LIT("");
}

/* The name a typedef, struct, union or enum declaration ends with:
   \b(?:typedef\b.*?|struct|union|enum)\s*\b([A-Za-z_]\w*)\s*[;{]?\s*$ searched from the left. */
static Str declared_type_name(Str text) {
    static const char *const KEYWORDS[] = { "typedef", "struct", "union", "enum" };
    for (size_t at = 0; at < text.length; at++) {
        if (!str_is_word_boundary(text, at)) {
            continue;
        }
        for (size_t k = 0; k < 4; k++) {
            Str keyword = str_from_cstr(KEYWORDS[k]);
            if (!str_starts_with(str_slice(text, at, text.length), keyword)) {
                continue;
            }
            size_t after = at + keyword.length;
            if (k > 0) {
                Str name = final_identifier(text, skip_spaces(text, after));
                if (name.length > 0) {
                    return name;
                }
                continue;
            }
            if (!str_is_word_boundary(text, after)) {
                continue;
            }
            /* typedef: any text on the same line (lazily), then white space, then the name. */
            for (size_t p = after; p <= text.length; p++) {
                Str name = final_identifier(text, skip_spaces(text, p));
                if (name.length > 0) {
                    return name;
                }
                if (p == text.length || text.data[p] == '\n') {
                    break;
                }
            }
        }
    }
    return STR_LIT("");
}

/* The name a declaration declares: the macro of a #define, the function before its '(', or
   the type a typedef/struct/union/enum ends with (_decl_names). Empty when none. */
static Str declared_name(Str declaration) {
    if (str_starts_with(declaration, STR_LIT("#define"))) {
        size_t p = 7;
        size_t spaced = skip_spaces(declaration, p);
        if (spaced > p && spaced < declaration.length
            && is_identifier_start(declaration.data[spaced])) {
            return str_slice(declaration, spaced, word_end(declaration, spaced));
        }
    }
    for (size_t at = 0; at < declaration.length; at++) {
        if (!is_identifier_start(declaration.data[at])) {
            continue;
        }
        size_t end = word_end(declaration, at);
        size_t p = skip_spaces(declaration, end);
        if (p < declaration.length && declaration.data[p] == '(') {
            Str name = str_slice(declaration, at, end);
            if (!str_equal(name, STR_LIT("__attribute__"))
                && !str_equal(name, STR_LIT("_Alignas"))) {
                return name;
            }
            break;
        }
    }
    return declared_type_name(declaration);
}

/* Whether a link sits in the first cell of a t-dsc row: the names listed by a page. */
static bool is_in_listed_names(const DocsHtmlNode *anchor) {
    const DocsHtmlNode *cell = nullptr;
    for (const DocsHtmlNode *up = anchor->parent; up != nullptr; up = up->parent) {
        if (docs_html_node_is(up, STR_LIT("td"))) {
            cell = up;
        } else if (docs_html_node_is(up, STR_LIT("tr"))) {
            if (!docs_html_node_has_class(up, STR_LIT("t-dsc")) || cell == nullptr) {
                return false;
            }
            for (size_t i = 0; i < up->children.count; i++) {
                DocsHtmlNode *child = docs_html_node_child(up, i);
                if (docs_html_node_is(child, STR_LIT("td"))) {
                    return child == cell;
                }
            }
            return false;
        }
    }
    return false;
}

typedef struct {
    Str term;
    Str target;
} IndexTerm;

/* The names a list links to, as terms for the pages they lead to. */
static void collect_index_terms(Reader *reader, const DocsHtmlNode *content, bool is_index,
                                Vec *terms) {
    Vec links;
    vec_init(&links, reader->scratch, sizeof(DocsHtmlNode *));
    docs_html_find_all(content, is_link, STR_LIT(""), &links);
    for (size_t i = 0; i < links.count; i++) {
        const DocsHtmlNode *anchor = *(DocsHtmlNode **)vec_at(&links, i);
        if (!is_index && !is_in_listed_names(anchor)) {
            continue;
        }
        Str target = site_link(reader->site, reader->arena, reader->page_path,
                               docs_html_node_attribute(anchor, STR_LIT("href")));
        if (target.length == 0 || str_starts_with(target, STR_LIT("http"))) {
            continue;
        }
        Str words = node_words(reader->scratch, anchor);
        size_t begin = 0;
        for (size_t at = 0; at <= words.length; ) {
            size_t space = at < words.length ? docs_text_space_length(words, at) : 0;
            bool is_separator = at < words.length && (space > 0 || words.data[at] == ',');
            if (at < words.length && !is_separator) {
                at += 1;
                continue;
            }
            Str word = without_call_parentheses(docs_text_strip(str_slice(words, begin, at)));
            if (is_identifier(word) || is_header_name(word)) {
                Str term = str_lower(reader->arena, word);
                *(IndexTerm *)vec_push(terms) = (IndexTerm){ term, target };
                if (word.data[0] == '<') {
                    *(IndexTerm *)vec_push(terms) = (IndexTerm){
                        str_lower(reader->arena, str_slice(word, 1, word.length - 1)), target,
                    };
                }
            }
            if (at == words.length) {
                break;
            }
            at += space > 0 ? space : 1;
            begin = at;
        }
    }
}

/* ------------------------------------------------------------------ anchors */

static void collect_anchors(const Vec *blocks, Map *anchors) {
    for (size_t i = 0; i < blocks->count; i++) {
        DocsBlock *block = *(DocsBlock **)vec_at(blocks, i);
        if (block->kind == DOCS_BLOCK_HEADING && block->id.length > 0) {
            map_put(anchors, block->id, block);
        } else if (block->kind == DOCS_BLOCK_LIST) {
            for (size_t k = 0; k < block->items.count; k++) {
                collect_anchors(*(Vec **)vec_at(&block->items, k), anchors);
            }
        }
    }
}

typedef struct {
    Map *pages;                 /* id -> DocsSourcePage * */
    Map *anchors;               /* id -> Map * of its heading anchors */
} AnchorFix;

static bool has_anchor(const AnchorFix *fix, Str page, Str anchor) {
    Map *anchors = map_get(fix->anchors, page);
    return anchors != nullptr && map_get(anchors, anchor) != nullptr;
}

static void fix_spans(const AnchorFix *fix, Vec *spans) {
    for (size_t i = 0; i < spans->count; i++) {
        DocsSpan *span = vec_at(spans, i);
        size_t found;
        if (span->link.length == 0 || str_find(span->link, STR_LIT("://"), &found)) {
            continue;
        }
        if (str_find(span->link, STR_LIT("#"), &found)) {
            Str page = str_slice(span->link, 0, found);
            if (!has_anchor(fix, page, str_slice(span->link, found + 1, span->link.length))) {
                span->link = page;
            }
        } else if (map_get(fix->pages, span->link) == nullptr) {
            span->link = STR_LIT("");
        }
    }
}

static void fix_blocks(const AnchorFix *fix, Vec *blocks) {
    for (size_t i = 0; i < blocks->count; i++) {
        DocsBlock *block = *(DocsBlock **)vec_at(blocks, i);
        if (block->kind == DOCS_BLOCK_HEADING || block->kind == DOCS_BLOCK_PARAGRAPH) {
            fix_spans(fix, &block->spans);
        } else if (block->kind == DOCS_BLOCK_LIST) {
            for (size_t k = 0; k < block->items.count; k++) {
                fix_blocks(fix, *(Vec **)vec_at(&block->items, k));
            }
        } else if (block->kind == DOCS_BLOCK_TABLE) {
            for (size_t r = 0; r < block->rows.count; r++) {
                Vec *row = vec_at(&block->rows, r);
                for (size_t c = 0; c < row->count; c++) {
                    fix_spans(fix, vec_at(row, c));
                }
            }
        }
    }
}

/* Links to an anchor that did not become a heading (loose MediaWiki ids) point at the page
   alone; links to pages not taken are dropped; keywords lose such anchors (_fix_anchors). */
static void fix_anchors(Arena *arena, Map *pages) {
    Map anchors;
    map_init(&anchors, arena);
    for (size_t i = 0; i < pages->entries.count; i++) {
        DocsSourcePage *page = ((MapEntry *)vec_at(&pages->entries, i))->value;
        Map *page_anchors = arena_alloc(arena, sizeof(Map));
        map_init(page_anchors, arena);
        collect_anchors(&page->blocks, page_anchors);
        map_put(&anchors, page->id, page_anchors);
    }
    AnchorFix fix = { pages, &anchors };
    for (size_t i = 0; i < pages->entries.count; i++) {
        DocsSourcePage *page = ((MapEntry *)vec_at(&pages->entries, i))->value;
        fix_blocks(&fix, &page->blocks);
    }
    for (size_t i = 0; i < pages->entries.count; i++) {
        DocsSourcePage *page = ((MapEntry *)vec_at(&pages->entries, i))->value;
        for (size_t k = 0; k < page->keywords.count; k++) {
            Str *keyword = vec_at(&page->keywords, k);
            Str prefix;
            Str term;
            Str anchor;
            docs_split_keyword(*keyword, &prefix, &term, &anchor);
            if (anchor.length > 0 && !has_anchor(&fix, page->id, anchor)) {
                *keyword = str_slice(*keyword, 0, prefix.length + term.length);
            }
        }
    }
}

/* ------------------------------------------------------------------ pages */

static Str kind_of(Str id, const Vec *declarations) {
    if (str_starts_with(id, STR_LIT("c/header/")) || str_equal(id, STR_LIT("c/header"))) {
        return STR_LIT("header");
    }
    if (str_starts_with(id, STR_LIT("c/keyword/"))) {
        return STR_LIT("keyword");
    }
    if (declarations->count == 0) {
        return STR_LIT("page");
    }
    for (size_t i = 0; i < declarations->count; i++) {
        size_t found;
        if (str_find(*(Str *)vec_at(declarations, i), STR_LIT("("), &found)) {
            return STR_LIT("function");
        }
    }
    return STR_LIT("symbol");
}

static Str parent_of(Reader *reader, const DocsHtmlNode *root) {
    const DocsHtmlNode *sub = docs_html_find_first(root, docs_html_node_has_id,
                                                   STR_LIT("contentSub"));
    if (sub == nullptr) {
        return STR_LIT("");
    }
    Vec links;
    vec_init(&links, reader->scratch, sizeof(DocsHtmlNode *));
    docs_html_find_all(sub, docs_html_node_is, STR_LIT("a"), &links);
    if (links.count == 0) {
        return STR_LIT("");
    }
    const DocsHtmlNode *last = *(DocsHtmlNode **)vec_at(&links, links.count - 1);
    Str href = docs_html_node_attribute(last, STR_LIT("href"));
    if (href.length == 0) {
        return STR_LIT("");
    }
    Str target = site_link(reader->site, reader->arena, reader->page_path, href);
    return str_starts_with(target, STR_LIT("http")) ? STR_LIT("") : target;
}

static void add_page_keywords(Reader *reader, DocsSourcePage *page) {
    Arena *arena = reader->arena;
    add_title_keywords(reader, &page->keywords, page->title);
    for (size_t i = 0; i < reader->wiki.declarations.count; i++) {
        Str name = declared_name(*(Str *)vec_at(&reader->wiki.declarations, i));
        if (name.length > 0) {
            add_keyword(reader, &page->keywords, "!", name);
        }
    }
    Map seen;
    map_init(&seen, reader->scratch);
    for (size_t i = 0; i < reader->wiki.syntax_words.count; i++) {
        Str written = *(Str *)vec_at(&reader->wiki.syntax_words, i);
        if (!is_syntax_word(written)) {
            continue;
        }
        Str word = docs_text_replace_spaces(reader->scratch, written, STR_LIT(""));
        if (map_get(&seen, word) != nullptr) {
            continue;
        }
        map_put(&seen, word, page);
        if (str_starts_with(word, STR_LIT("#"))) {
            add_keyword(reader, &page->keywords, "!", word);
            add_keyword(reader, &page->keywords, "", str_slice(word, 1, word.length));
        } else if (str_starts_with(page->id, STR_LIT("c/language/"))) {
            add_keyword(reader, &page->keywords, "", word);
        }
    }
    if (str_equal(page->id, STR_LIT("c"))) {
        *(Str *)vec_push(&page->keywords) = STR_LIT("c");
        *(Str *)vec_push(&page->keywords) = STR_LIT("c reference");
    }
    *(Str *)vec_push(&page->keywords) = str_format(arena, "~%.*s", STR_PRINT(page->title));
}

static DocsBlock *title_block(Arena *arena, Str title) {
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = 1;
    *(DocsSpan *)vec_push(&heading->spans) = (DocsSpan){ title, DOCS_FORMAT_PLAIN, STR_LIT("") };
    return heading;
}

static DocsBlock *source_block(Arena *arena, Str id) {
    DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    Str address = str_format(arena, "%s%.*s", SITE, STR_PRINT(id));
    Str license = str_format(arena, " \u00b7 %s", LICENSE_NOTE);
    *(DocsSpan *)vec_push(&paragraph->spans) =
        (DocsSpan){ STR_LIT("Source: "), DOCS_FORMAT_PLAIN, STR_LIT("") };
    *(DocsSpan *)vec_push(&paragraph->spans) = (DocsSpan){ address, DOCS_FORMAT_PLAIN, address };
    *(DocsSpan *)vec_push(&paragraph->spans) =
        (DocsSpan){ license, DOCS_FORMAT_PLAIN, STR_LIT("") };
    return paragraph;
}

/* One page of the archive; nullptr when it has no content. Its index terms go to `terms`. */
static DocsSourcePage *convert_page(Reader *reader, Str id, Str html, Vec *terms) {
    Arena *arena = reader->arena;
    Arena *scratch = reader->scratch;
    DocsHtmlNode *root = docs_html_tree(scratch, html);
    const DocsHtmlNode *heading = docs_html_find_first(root, docs_html_node_has_id,
                                                       STR_LIT("firstHeading"));
    Str title = id;
    if (heading != nullptr) {
        Str text = docs_html_node_text(scratch, heading);
        Str collapsed = docs_text_replace_spaces(scratch, text, STR_LIT(" "));
        title = str_copy(arena, docs_text_strip(collapsed));
    }
    const DocsHtmlNode *content = docs_html_find_first(root, docs_html_node_has_id,
                                                       STR_LIT("mw-content-text"));
    if (content == nullptr) {
        return nullptr;
    }
    Vec *blocks = docs_mediawiki_blocks(&reader->wiki, content);
    Str parent = parent_of(reader, root);

    DocsSourcePage *page = docs_source_page_new(arena, id, str_from_cstr(LIBRARY), title,
                                                kind_of(id, &reader->wiki.declarations));
    page->parent = parent;
    const Vec *declarations = &reader->wiki.declarations;
    page->signature = declarations->count > 0 ? *(Str *)vec_at(declarations, 0) : STR_LIT("");
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, title);
    for (size_t i = 0; i < blocks->count; i++) {
        *(DocsBlock **)vec_push(&page->blocks) = *(DocsBlock **)vec_at(blocks, i);
    }
    *(DocsBlock **)vec_push(&page->blocks) = source_block(arena, id);
    add_page_keywords(reader, page);
    collect_index_terms(reader, content, is_index_page(id), terms);
    return page;
}

static int compare_ids(const void *a, const void *b) {
    Str x = *(const Str *)a;
    Str y = *(const Str *)b;
    size_t common = x.length < y.length ? x.length : y.length;
    int order = common > 0 ? memcmp(x.data, y.data, common) : 0;
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

bool docs_cppreference_import(Arena *arena, Str path, [[maybe_unused]] Str version, Vec *pages,
                              Error *error) {
    Str bytes;
    DocsZip zip;
    if (!file_read_all(arena, path, &bytes, error) || !docs_zip_open(arena, bytes, &zip, error)) {
        return false;
    }
    /* The pages taken, by id; the value is the zip entry. Paths are rebuilt from
       "reference/en/" on, as cppref.py's read_archive did, for the links to resolve. */
    Map wanted;
    map_init(&wanted, arena);
    Map paths;
    map_init(&paths, arena);
    for (size_t i = 0; i < zip.entries.count; i++) {
        const DocsZipEntry *entry = vec_at(&zip.entries, i);
        size_t found;
        if (!str_ends_with(entry->name, STR_LIT(".html"))
            || !str_find(entry->name, STR_LIT("reference/en/"), &found)) {
            continue;
        }
        Str id = page_id_of(entry->name);
        if (!is_wanted(id)) {
            continue;
        }
        map_put(&wanted, id, (void *)entry);
        Str *page_path = arena_alloc(arena, sizeof(Str));
        *page_path = str_slice(entry->name, found, entry->name.length);
        map_put(&paths, id, page_path);
    }
    Vec ids;
    vec_init(&ids, arena, sizeof(Str));
    for (size_t i = 0; i < wanted.entries.count; i++) {
        *(Str *)vec_push(&ids) = ((MapEntry *)vec_at(&wanted.entries, i))->key;
    }
    qsort(ids.items, ids.count, sizeof(Str), compare_ids);

    Site site = { &wanted };
    Map converted;              /* id -> DocsSourcePage *, sorted by id */
    map_init(&converted, arena);
    Vec terms;
    vec_init(&terms, arena, sizeof(IndexTerm));
    for (size_t i = 0; i < ids.count; i++) {
        Str id = *(Str *)vec_at(&ids, i);
        Arena scratch;
        arena_init(&scratch, 1 << 20);
        Str html;
        if (!docs_zip_read(&scratch, &zip, map_get(&wanted, id), &html, error)) {
            arena_free(&scratch);
            return false;
        }
        Reader reader = {
            .arena = arena, .scratch = &scratch, .site = &site,
            .page_path = *(Str *)map_get(&paths, id),
        };
        docs_mediawiki_init(&reader.wiki, arena, &scratch, &reader, reader_link);
        DocsSourcePage *page = convert_page(&reader, id, html, &terms);
        if (page != nullptr) {
            map_put(&converted, id, page);
        }
        arena_free(&scratch);
    }

    for (size_t i = 0; i < terms.count; i++) {
        const IndexTerm *term = vec_at(&terms, i);
        Str page_id = term->target;
        Str anchor = STR_LIT("");
        size_t hash;
        if (str_find(term->target, STR_LIT("#"), &hash)) {
            page_id = str_slice(term->target, 0, hash);
            anchor = str_slice(term->target, hash + 1, term->target.length);
        }
        DocsSourcePage *page = map_get(&converted, page_id);
        if (page == nullptr || is_index_page(page_id)) {
            continue;
        }
        *(Str *)vec_push(&page->keywords) =
            anchor.length > 0
                ? str_format(arena, "@%.*s#%.*s", STR_PRINT(term->term), STR_PRINT(anchor))
                : str_format(arena, "@%.*s", STR_PRINT(term->term));
    }
    fix_anchors(arena, &converted);

    vec_init(pages, arena, sizeof(DocsSourcePage *));
    for (size_t i = 0; i < converted.entries.count; i++) {
        *(DocsSourcePage **)vec_push(pages) = ((MapEntry *)vec_at(&converted.entries, i))->value;
    }
    return true;
}
