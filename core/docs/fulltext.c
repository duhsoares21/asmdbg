/*
 * docs/fulltext.c — the full-text index, the query, bm25 and the snippet. See fulltext.h.
 *
 * Building tokenizes every column once and keeps, for each distinct word, the list of places
 * it occurs. A phrase of the query is found by walking the places of its first word and
 * checking that each following word is at the next position of the same column. The names
 * in the bm25 and snippet functions follow SQLite's (nHit, aSeen, iBestStart...) translated
 * to words, so they can be read side by side with ext/fts5/fts5_aux.c.
 */
#include "docs/fulltext.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A word of the query and every place it occurs, by row, column and position. */
typedef struct {
    size_t length;              /* words in the phrase */
    DocsPosting *places;        /* where the phrase starts */
    size_t place_count;
    size_t row_count;           /* rows with at least one place: FTS5's nHit */
} DocsPhrase;

typedef struct {
    const DocsPosting *items;
    size_t count;
} PostingList;

/* An occurrence of a word while building: `word` is the word's number. */
typedef struct {
    uint32_t word;
    uint32_t row;
    uint32_t position;
    DocsColumn column;
} RawPosting;

constexpr int SNIPPET_WORDS = 12;
static const char SNIPPET_OPEN[] = "\x02";
static const char SNIPPET_CLOSE[] = "\x03";
static const char SNIPPET_ELLIPSIS[] = "\xE2\x80\xA6";

/* bm25's weight of each column: the table's columns are id, title, keywords, body and the
   weights 10.0, 8.0, 1.0 went to the first three; a column with no weight counts 1.0. */
static const double COLUMN_WEIGHTS[DOCS_COLUMN_COUNT] = { 8.0, 1.0, 1.0 };

/* ------------------------------------------------------------------ building */

static int compare_words(const void *a, const void *b) {
    Str x = (*(DocsWord *const *)a)->word;
    Str y = (*(DocsWord *const *)b)->word;
    int order = memcmp(x.data, y.data, x.length < y.length ? x.length : y.length);
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

/* The word called `folded`, added on first sight. While building, `first` holds the word's
   number (its place in `by_number`); docs_fulltext_build turns it into the real offset. */
static DocsWord *intern(DocsFulltext *fulltext, Arena *arena, Vec *by_number, Str folded) {
    DocsWord *word = map_get(&fulltext->words, folded);
    if (word == nullptr) {
        word = arena_alloc(arena, sizeof *word);
        word->word = str_copy(arena, folded);
        word->first = by_number->count;
        map_put(&fulltext->words, word->word, word);
        *(DocsWord **)vec_push(by_number) = word;
    }
    return word;
}

void docs_fulltext_build(DocsFulltext *fulltext, Arena *arena, const Str *columns,
                         size_t row_count) {
    *fulltext = (DocsFulltext){ .row_count = row_count };
    docs_word_rules_init(&fulltext->rules, arena);
    map_init(&fulltext->words, arena);
    fulltext->column_sizes = arena_alloc(arena, row_count * DOCS_COLUMN_COUNT * sizeof(uint32_t));

    /* The occurrences go to an arena of their own so the list grows in place. */
    Arena raw_arena;
    arena_init(&raw_arena, 64 * 1024 * 1024);
    Arena word_arena;
    arena_init(&word_arena, 64 * 1024);
    Vec raw;
    vec_init(&raw, &raw_arena, sizeof(RawPosting));
    Vec by_number;
    vec_init(&by_number, arena, sizeof(DocsWord *));
    for (size_t row = 0; row < row_count; row++) {
        for (size_t column = 0; column < DOCS_COLUMN_COUNT; column++) {
            DocsTokenizer tokenizer;
            docs_tokenizer_init(&tokenizer, &fulltext->rules, &word_arena,
                                columns[row * DOCS_COLUMN_COUNT + column]);
            uint32_t position = 0;
            DocsToken token;
            while (docs_tokenizer_next(&tokenizer, &token)) {
                DocsWord *word = intern(fulltext, arena, &by_number, token.folded);
                word->count += 1;
                *(RawPosting *)vec_push(&raw) = (RawPosting){
                    (uint32_t)word->first, (uint32_t)row, position, (DocsColumn)column,
                };
                position += 1;
            }
            fulltext->column_sizes[row * DOCS_COLUMN_COUNT + column] = position;
            fulltext->total_size += position;
        }
    }

    /* Group the occurrences by word, keeping their order inside each group. */
    fulltext->word_count = by_number.count;
    DocsWord **words = by_number.items;
    size_t *next = arena_alloc(&word_arena, (by_number.count + 1) * sizeof(size_t));
    size_t offset = 0;
    for (size_t i = 0; i < by_number.count; i++) {
        next[i] = offset;
        words[i]->first = offset;
        offset += words[i]->count;
    }
    fulltext->postings = arena_alloc(arena, (raw.count + 1) * sizeof(DocsPosting));
    const RawPosting *all = raw.items;
    for (size_t i = 0; i < raw.count; i++) {
        fulltext->postings[next[all[i].word]++] = (DocsPosting){
            all[i].row, all[i].position, all[i].column,
        };
    }

    fulltext->sorted_words = arena_alloc(arena, (by_number.count + 1) * sizeof(DocsWord *));
    memcpy(fulltext->sorted_words, words, by_number.count * sizeof(DocsWord *));
    qsort(fulltext->sorted_words, by_number.count, sizeof(DocsWord *), compare_words);
    arena_free(&word_arena);
    arena_free(&raw_arena);
}

/* ------------------------------------------------------------------ the query */

static int compare_postings(const void *a, const void *b) {
    const DocsPosting *x = a;
    const DocsPosting *y = b;
    if (x->row != y->row) {
        return x->row < y->row ? -1 : 1;
    }
    if (x->column != y->column) {
        return x->column < y->column ? -1 : 1;
    }
    return (x->position > y->position) - (x->position < y->position);
}

static PostingList word_postings(const DocsFulltext *fulltext, Str folded) {
    const DocsWord *word = map_get(&fulltext->words, folded);
    return word != nullptr ? (PostingList){ fulltext->postings + word->first, word->count }
                           : (PostingList){ nullptr, 0 };
}

/* Every place of every word that starts with `prefix`, in row, column, position order. */
static PostingList prefix_postings(const DocsFulltext *fulltext, Arena *arena, Str prefix) {
    size_t low = 0;
    size_t high = fulltext->word_count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        Str word = fulltext->sorted_words[middle]->word;
        size_t common = word.length < prefix.length ? word.length : prefix.length;
        int order = memcmp(word.data, prefix.data, common);
        if (order < 0 || (order == 0 && word.length < prefix.length)) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    size_t end = low;
    size_t total = 0;
    while (end < fulltext->word_count && str_starts_with(fulltext->sorted_words[end]->word, prefix)) {
        total += fulltext->sorted_words[end]->count;
        end += 1;
    }
    if (end - low == 1) {
        const DocsWord *word = fulltext->sorted_words[low];
        return (PostingList){ fulltext->postings + word->first, word->count };
    }
    DocsPosting *merged = arena_alloc(arena, (total + 1) * sizeof(DocsPosting));
    size_t count = 0;
    for (size_t i = low; i < end; i++) {
        const DocsWord *word = fulltext->sorted_words[i];
        memcpy(merged + count, fulltext->postings + word->first, word->count * sizeof(DocsPosting));
        count += word->count;
    }
    qsort(merged, count, sizeof(DocsPosting), compare_postings);
    return (PostingList){ merged, count };
}

static bool list_contains(PostingList list, DocsPosting wanted) {
    return list.count > 0
        && bsearch(&wanted, list.items, list.count, sizeof(DocsPosting), compare_postings) != nullptr;
}

/* The phrase made of `words` (folded); with `is_prefix`, its last word is a prefix. */
static DocsPhrase find_phrase(const DocsFulltext *fulltext, Arena *arena, const Vec *words,
                              bool is_prefix) {
    PostingList *lists = arena_alloc(arena, words->count * sizeof(PostingList));
    for (size_t k = 0; k < words->count; k++) {
        Str word = *(Str *)vec_at(words, k);
        lists[k] = is_prefix && k + 1 == words->count ? prefix_postings(fulltext, arena, word)
                                                      : word_postings(fulltext, word);
    }
    Vec places;
    vec_init(&places, arena, sizeof(DocsPosting));
    DocsPhrase phrase = { .length = words->count };
    uint32_t last_row = UINT32_MAX;
    for (size_t i = 0; i < lists[0].count; i++) {
        DocsPosting start = lists[0].items[i];
        bool is_whole = true;
        for (size_t k = 1; k < words->count && is_whole; k++) {
            is_whole = list_contains(lists[k], (DocsPosting){ start.row, start.position + (uint32_t)k,
                                                              start.column });
        }
        if (is_whole) {
            *(DocsPosting *)vec_push(&places) = start;
            phrase.row_count += start.row != last_row;
            last_row = start.row;
        }
    }
    phrase.places = places.items;
    phrase.place_count = places.count;
    return phrase;
}

/* Python's re.findall(r"[\w]+", query): letters, digits and '_'. */
static Vec query_words(const DocsWordRules *rules, Arena *arena, Str query) {
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    size_t at = 0;
    size_t begin = 0;
    bool is_inside = false;
    while (at < query.length) {
        size_t here = at;
        uint32_t code = docs_read_utf8(query, &at);
        uint32_t folded;
        bool is_word = code == '_' || docs_word_rules_classify(rules, code, &folded) == DOCS_CHAR_WORD;
        if (is_word && !is_inside) {
            begin = here;
        } else if (!is_word && is_inside) {
            *(Str *)vec_push(&words) = str_slice(query, begin, here);
        }
        is_inside = is_word;
    }
    if (is_inside) {
        *(Str *)vec_push(&words) = str_slice(query, begin, query.length);
    }
    return words;
}

/* The folded words of one query word: FTS5 tokenizes each quoted phrase. */
static Vec phrase_words(const DocsFulltext *fulltext, Arena *arena, Str text) {
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    DocsTokenizer tokenizer;
    docs_tokenizer_init(&tokenizer, &fulltext->rules, arena, text);
    DocsToken token;
    while (docs_tokenizer_next(&tokenizer, &token)) {
        *(Str *)vec_push(&words) = str_copy(arena, token.folded);
    }
    return words;
}

/* fts5Bm25Function for one row; `frequencies` holds the weighted count of each phrase. */
static double bm25(const DocsFulltext *fulltext, const DocsMatch *match, const double *frequencies,
                   uint32_t row) {
    const double k1 = 1.2;
    const double b = 0.75;
    double average = (double)fulltext->total_size / (double)fulltext->row_count;
    double size = 0.0;
    for (size_t column = 0; column < DOCS_COLUMN_COUNT; column++) {
        size += fulltext->column_sizes[row * DOCS_COLUMN_COUNT + column];
    }
    double score = 0.0;
    for (size_t i = 0; i < match->phrases.count; i++) {
        const DocsPhrase *phrase = vec_at(&match->phrases, i);
        double hits = (double)phrase->row_count;
        double idf = log(((double)fulltext->row_count - hits + 0.5) / (hits + 0.5));
        if (idf <= 0.0) {
            idf = 1e-6;
        }
        score += idf * ((frequencies[i] * (k1 + 1.0))
                        / (frequencies[i] + k1 * (1 - b + b * size / average)));
    }
    return -1.0 * score;
}

static int compare_hits(const void *a, const void *b) {
    const DocsHit *x = a;
    const DocsHit *y = b;
    if (x->score != y->score) {
        return x->score < y->score ? -1 : 1;
    }
    return (x->row > y->row) - (x->row < y->row);
}

/* The rows every phrase occurs in, walking the place lists side by side. */
static void collect_hits(const DocsFulltext *fulltext, Arena *arena, DocsMatch *match) {
    size_t count = match->phrases.count;
    DocsPhrase *phrases = match->phrases.items;
    size_t *cursors = arena_alloc(arena, count * sizeof(size_t));
    double *frequencies = arena_alloc(arena, count * sizeof(double));
    for (;;) {
        uint32_t row = 0;
        for (size_t i = 0; i < count; i++) {
            if (cursors[i] == phrases[i].place_count) {
                return;
            }
            if (phrases[i].places[cursors[i]].row > row) {
                row = phrases[i].places[cursors[i]].row;
            }
        }
        bool is_everywhere = true;
        for (size_t i = 0; i < count; i++) {
            while (cursors[i] < phrases[i].place_count && phrases[i].places[cursors[i]].row < row) {
                cursors[i] += 1;
            }
            is_everywhere = is_everywhere && cursors[i] < phrases[i].place_count
                         && phrases[i].places[cursors[i]].row == row;
        }
        if (!is_everywhere) {
            continue;
        }
        for (size_t i = 0; i < count; i++) {
            frequencies[i] = 0.0;
            while (cursors[i] < phrases[i].place_count && phrases[i].places[cursors[i]].row == row) {
                frequencies[i] += COLUMN_WEIGHTS[phrases[i].places[cursors[i]].column];
                cursors[i] += 1;
            }
        }
        *(DocsHit *)vec_push(&match->hits) = (DocsHit){ row, bm25(fulltext, match, frequencies, row) };
    }
}

void docs_fulltext_match(const DocsFulltext *fulltext, Arena *arena, Str query,
                         DocsMatch *match) {
    vec_init(&match->phrases, arena, sizeof(DocsPhrase));
    vec_init(&match->hits, arena, sizeof(DocsHit));
    Vec words = query_words(&fulltext->rules, arena, query);
    for (size_t i = 0; i < words.count; i++) {
        Vec folded = phrase_words(fulltext, arena, *(Str *)vec_at(&words, i));
        if (folded.count > 0) {     /* FTS5 drops a phrase with no words */
            *(DocsPhrase *)vec_push(&match->phrases) = find_phrase(fulltext, arena, &folded,
                                                                   i + 1 == words.count);
        }
    }
    if (match->phrases.count == 0 || fulltext->row_count == 0) {
        return;
    }
    collect_hits(fulltext, arena, match);
    qsort(match->hits.items, match->hits.count, sizeof(DocsHit), compare_hits);
}

/* ------------------------------------------------------------------ the snippet */

/* A phrase found in the body of the row: FTS5's "instance". */
typedef struct {
    int position;
    int phrase;
} Instance;

typedef struct {
    const Instance *items;
    size_t count;
    const DocsPhrase *phrases;
} Instances;

static int compare_instances(const void *a, const void *b) {
    const Instance *x = a;
    const Instance *y = b;
    if (x->position != y->position) {
        return x->position < y->position ? -1 : 1;
    }
    return (x->phrase > y->phrase) - (x->phrase < y->phrase);
}

/* The places of every phrase in the body of `row`, by position (equal: phrase order). */
static Instances body_instances(const DocsMatch *match, Arena *arena, uint32_t row) {
    Vec found;
    vec_init(&found, arena, sizeof(Instance));
    const DocsPhrase *phrases = match->phrases.items;
    for (size_t i = 0; i < match->phrases.count; i++) {
        size_t low = 0;
        size_t high = phrases[i].place_count;
        DocsPosting first = { row, 0, DOCS_COLUMN_BODY };
        while (low < high) {
            size_t middle = (low + high) / 2;
            if (compare_postings(&phrases[i].places[middle], &first) < 0) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        for (size_t k = low; k < phrases[i].place_count && phrases[i].places[k].row == row; k++) {
            *(Instance *)vec_push(&found) = (Instance){ (int)phrases[i].places[k].position, (int)i };
        }
    }
    qsort(found.items, found.count, sizeof(Instance), compare_instances);
    return (Instances){ found.items, found.count, phrases };
}

/* fts5SnippetScore: how good the window of SNIPPET_WORDS starting at `start` is (1000 for
   each phrase seen first in it, 1 for repeats), and where to start it so the phrases found
   sit in its middle. */
static int snippet_score(Instances instances, uint8_t *seen, size_t phrase_count, int doc_size,
                         int start, int *adjusted) {
    memset(seen, 0, phrase_count);
    int score = 0;
    int first = -1;
    int last = 0;
    int64_t end = (int64_t)start + SNIPPET_WORDS;
    for (size_t i = 0; i < instances.count; i++) {
        int position = instances.items[i].position;
        int phrase = instances.items[i].phrase;
        if (position >= start && position < end) {
            score += seen[phrase] ? 1 : 1000;
            seen[phrase] = 1;
            if (first < 0) {
                first = position;
            }
            last = position + (int)instances.phrases[phrase].length;
        }
    }
    if (adjusted != nullptr) {
        int64_t adjust = first - (SNIPPET_WORDS - (last - first)) / 2;
        if (adjust + SNIPPET_WORDS > doc_size) {
            adjust = doc_size - SNIPPET_WORDS;
        }
        *adjusted = adjust < 0 ? 0 : (int)adjust;
    }
    return score;
}

/* fts5SentenceFinderCb: the words that start a sentence (after '.' or ':' and white space). */
static Vec sentence_starts(const DocsFulltext *fulltext, Arena *arena, Str body) {
    Vec starts;
    vec_init(&starts, arena, sizeof(int));
    DocsTokenizer tokenizer;
    docs_tokenizer_init(&tokenizer, &fulltext->rules, arena, body);
    DocsToken token;
    int position = 0;
    while (docs_tokenizer_next(&tokenizer, &token)) {
        if (position == 0) {
            *(int *)vec_push(&starts) = 0;
        } else {
            size_t i = token.begin;
            char c = 0;
            while (i > 0) {
                c = body.data[i - 1];
                if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                    break;
                }
                i -= 1;
            }
            if (i != token.begin && i > 0 && (c == '.' || c == ':')) {
                *(int *)vec_push(&starts) = position;
            }
        }
        position += 1;
    }
    return starts;
}

/* The best window of the body: fts5SnippetFunction's loop over the instances. */
static int best_start(const DocsFulltext *fulltext, Arena *arena, Instances instances, size_t phrase_count,
                      int doc_size, Str body) {
    Vec starts = sentence_starts(fulltext, arena, body);
    const int *first = starts.items;
    uint8_t *seen = arena_alloc(arena, phrase_count + 1);
    int best_score = 0;
    int best = 0;
    for (size_t ii = 0; ii < instances.count; ii++) {
        int position = instances.items[ii].position;
        int adjusted;
        int score = snippet_score(instances, seen, phrase_count, doc_size, position, &adjusted);
        if (score > best_score) {
            best_score = score;
            best = adjusted;
        }
        if (starts.count > 0 && doc_size > SNIPPET_WORDS) {
            size_t jj = 0;
            while (jj + 1 < starts.count && first[jj + 1] <= position) {
                jj += 1;
            }
            if (first[jj] < position) {
                score = snippet_score(instances, seen, phrase_count, doc_size, first[jj], nullptr);
                score += first[jj] == 0 ? 120 : 100;
                if (score > best_score) {
                    best_score = score;
                    best = first[jj];
                }
            }
        }
    }
    return best;
}

/* fts5CInstIter: the phrase instances merged where they overlap. */
typedef struct {
    Instances instances;
    size_t next;
    int start;                  /* -1: no more */
    int end;
} Coalesced;

static void coalesced_next(Coalesced *iterator) {
    iterator->start = -1;
    iterator->end = -1;
    while (iterator->next < iterator->instances.count) {
        const Instance *instance = &iterator->instances.items[iterator->next];
        int end = instance->position - 1 + (int)iterator->instances.phrases[instance->phrase].length;
        if (iterator->start < 0) {
            iterator->start = instance->position;
            iterator->end = end;
        } else if (instance->position <= iterator->end) {
            if (end > iterator->end) {
                iterator->end = end;
            }
        } else {
            break;
        }
        iterator->next += 1;
    }
}

/* fts5HighlightCb restricted to a range of words, as snippet() uses it. */
typedef struct {
    Str text;
    StrBuilder output;
    Coalesced phrases;
    int range_start;
    int range_end;
    size_t copied;              /* text[0 .. copied) is in the output */
    bool is_open;
} Highlight;

static void copy_to(Highlight *highlight, size_t end) {
    str_builder_append(&highlight->output, str_slice(highlight->text, highlight->copied, end));
    highlight->copied = end;
}

static void highlight_word(Highlight *highlight, int position, size_t begin, size_t end) {
    if (highlight->range_start != 0 && position == highlight->range_start) {
        highlight->copied = begin;
    }
    if (highlight->is_open && (position <= highlight->phrases.start || highlight->phrases.start < 0)
        && begin > highlight->copied) {
        str_builder_append(&highlight->output, STR_LIT(SNIPPET_CLOSE));
        highlight->is_open = false;
    }
    if (position == highlight->phrases.start && !highlight->is_open) {
        copy_to(highlight, begin);
        str_builder_append(&highlight->output, STR_LIT(SNIPPET_OPEN));
        highlight->is_open = true;
    }
    if (position == highlight->phrases.end) {
        if (!highlight->is_open) {
            str_builder_append(&highlight->output, STR_LIT(SNIPPET_OPEN));
            highlight->is_open = true;
        }
        copy_to(highlight, end);
        coalesced_next(&highlight->phrases);
    }
    if (position == highlight->range_end) {
        if (highlight->is_open) {
            if (highlight->phrases.start >= 0 && position >= highlight->phrases.start) {
                copy_to(highlight, end);
            }
            str_builder_append(&highlight->output, STR_LIT(SNIPPET_CLOSE));
            highlight->is_open = false;
        }
        copy_to(highlight, end);
    }
}

Str docs_fulltext_snippet(const DocsFulltext *fulltext, Arena *arena, const DocsMatch *match,
                          uint32_t row, Str body) {
    Instances instances = body_instances(match, arena, row);
    int doc_size = (int)fulltext->column_sizes[row * DOCS_COLUMN_COUNT + DOCS_COLUMN_BODY];
    int start = best_start(fulltext, arena, instances, match->phrases.count, doc_size, body);

    Highlight highlight = {
        .text = body,
        .phrases = { .instances = instances },
        .range_start = start,
        .range_end = start + SNIPPET_WORDS - 1,
    };
    str_builder_init(&highlight.output, arena);
    coalesced_next(&highlight.phrases);
    if (start > 0) {
        str_builder_append(&highlight.output, STR_LIT(SNIPPET_ELLIPSIS));
    }
    while (highlight.phrases.start >= 0 && highlight.phrases.start < start) {
        coalesced_next(&highlight.phrases);
    }
    DocsTokenizer tokenizer;
    docs_tokenizer_init(&tokenizer, &fulltext->rules, arena, body);
    DocsToken token;
    int position = 0;
    while (position <= highlight.range_end && docs_tokenizer_next(&tokenizer, &token)) {
        if (position >= highlight.range_start) {
            highlight_word(&highlight, position, token.begin, token.end);
        }
        position += 1;
    }
    if (highlight.is_open) {
        str_builder_append(&highlight.output, STR_LIT(SNIPPET_CLOSE));
    }
    if (highlight.range_end >= doc_size - 1) {
        copy_to(&highlight, body.length);
    } else {
        str_builder_append(&highlight.output, STR_LIT(SNIPPET_ELLIPSIS));
    }
    return str_builder_result(&highlight.output);
}
