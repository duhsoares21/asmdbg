/*
 * docs/unicode61.c — the unicode61 tokenizer. See unicode61.h.
 *
 * The walk is the one of SQLite's fts5UnicodeTokenize (ext/fts5/fts5_tokenize.c): skip
 * separators up to a character that starts a word, then take characters while they are word
 * characters or accents. ASCII goes through a table of its own, since nearly all of the
 * documentation is ASCII.
 */
#include "docs/unicode61.h"

#include <assert.h>
#include <stdlib.h>

typedef struct {
    uint32_t first;
    uint32_t last;
} DocsCodeRange;

typedef struct {
    uint32_t code;
    uint32_t to;                /* DROPPED: a combining accent */
} DocsFold;

constexpr uint32_t DROPPED = 0xFFFFFFFF;

static const char UNICODE61[] = {
#embed "unicode61.txt"
};

/* ------------------------------------------------------------------ the table */

static uint32_t parse_hex(Str text, size_t *at) {
    uint32_t value = 0;
    while (*at < text.length && text.data[*at] != ' ' && text.data[*at] != '\n') {
        char c = text.data[*at];
        value = value * 16 + (uint32_t)(c <= '9' ? c - '0' : c - 'A' + 10);
        *at += 1;
    }
    return value;
}

void docs_word_rules_init(DocsWordRules *rules, Arena *arena) {
    vec_init(&rules->separators, arena, sizeof(DocsCodeRange));
    vec_init(&rules->folds, arena, sizeof(DocsFold));
    Str text = { UNICODE61, sizeof UNICODE61 };
    size_t at = 0;
    while (at < text.length) {
        char kind = text.data[at];
        if (kind == 'S' || kind == 'F') {
            at += 2;
            uint32_t first = parse_hex(text, &at);
            at += 1;
            if (kind == 'S') {
                *(DocsCodeRange *)vec_push(&rules->separators) = (DocsCodeRange){ first, parse_hex(text, &at) };
            } else if (text.data[at] == '-') {
                *(DocsFold *)vec_push(&rules->folds) = (DocsFold){ first, DROPPED };
            } else {
                *(DocsFold *)vec_push(&rules->folds) = (DocsFold){ first, parse_hex(text, &at) };
            }
        }
        while (at < text.length && text.data[at] != '\n') {
            at += 1;
        }
        at += 1;
    }
    for (uint32_t c = 0; c < 128; c++) {
        uint32_t folded;
        rules->is_ascii_word[c] = docs_word_rules_classify(rules, c, &folded) == DOCS_CHAR_WORD;
    }
}

static int compare_range(const void *key, const void *item) {
    uint32_t code = *(const uint32_t *)key;
    const DocsCodeRange *range = item;
    return code < range->first ? -1 : code > range->last ? 1 : 0;
}

static int compare_fold(const void *key, const void *item) {
    uint32_t code = *(const uint32_t *)key;
    uint32_t other = ((const DocsFold *)item)->code;
    return code < other ? -1 : code > other ? 1 : 0;
}

DocsCharKind docs_word_rules_classify(const DocsWordRules *rules, uint32_t code,
                                      uint32_t *folded) {
    if (code == 0 || bsearch(&code, rules->separators.items, rules->separators.count,
                             sizeof(DocsCodeRange), compare_range) != nullptr) {
        return DOCS_CHAR_SEPARATOR;
    }
    const DocsFold *fold = bsearch(&code, rules->folds.items, rules->folds.count,
                                   sizeof(DocsFold), compare_fold);
    if (fold != nullptr && fold->to == DROPPED) {
        return DOCS_CHAR_ACCENT;
    }
    *folded = fold != nullptr ? fold->to : code;
    return DOCS_CHAR_WORD;
}

/* ------------------------------------------------------------------ the walk */

uint32_t docs_read_utf8(Str text, size_t *at) {
    uint8_t lead = (uint8_t)text.data[*at];
    *at += 1;
    if (lead < 0xC0) {
        return lead;
    }
    uint32_t code = lead >= 0xF0 ? lead & 0x07u : lead >= 0xE0 ? lead & 0x0Fu : lead & 0x1Fu;
    while (*at < text.length && ((uint8_t)text.data[*at] & 0xC0) == 0x80) {
        code = (code << 6) | ((uint8_t)text.data[*at] & 0x3Fu);
        *at += 1;
    }
    return code;
}

void docs_tokenizer_init(DocsTokenizer *tokenizer, const DocsWordRules *rules, Arena *arena,
                         Str text) {
    *tokenizer = (DocsTokenizer){ .rules = rules, .text = text };
    str_builder_init(&tokenizer->folded, arena);
}

/* Takes the character at `at` into the word if it belongs there; `can_start` says whether
   the word is still empty (then an accent does not count). */
static bool take_char(DocsTokenizer *tokenizer, bool can_start) {
    Str text = tokenizer->text;
    uint8_t byte = (uint8_t)text.data[tokenizer->at];
    if (byte < 0x80) {
        if (!tokenizer->rules->is_ascii_word[byte]) {
            return false;
        }
        str_builder_append_char(&tokenizer->folded, byte >= 'A' && byte <= 'Z' ? (char)(byte + 32)
                                                                              : (char)byte);
        tokenizer->at += 1;
        return true;
    }
    size_t next = tokenizer->at;
    uint32_t folded = 0;
    DocsCharKind kind = docs_word_rules_classify(tokenizer->rules, docs_read_utf8(text, &next),
                                                 &folded);
    if (kind == DOCS_CHAR_SEPARATOR || (kind == DOCS_CHAR_ACCENT && can_start)) {
        if (can_start) {
            tokenizer->at = next;   /* a separator before the word: skip it */
        }
        return false;
    }
    if (kind == DOCS_CHAR_WORD) {
        str_builder_append_utf8(&tokenizer->folded, folded);
    }
    tokenizer->at = next;
    return true;
}

bool docs_tokenizer_next(DocsTokenizer *tokenizer, DocsToken *token) {
    Str text = tokenizer->text;
    tokenizer->folded.length = 0;
    size_t begin = 0;
    bool is_started = false;
    while (!is_started) {
        if (tokenizer->at >= text.length) {
            return false;
        }
        begin = tokenizer->at;
        is_started = take_char(tokenizer, true);
        if (!is_started && (uint8_t)text.data[begin] < 0x80) {
            tokenizer->at += 1;
        }
    }
    while (tokenizer->at < text.length && take_char(tokenizer, false)) {
    }
    assert(tokenizer->at > begin);
    *token = (DocsToken){ str_builder_result(&tokenizer->folded), begin, tokenizer->at };
    return true;
}
