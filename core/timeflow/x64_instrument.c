/*
 * timeflow/x64_instrument.c — see x64_instrument.h. The added code and the map are written
 * by timeflow/x64_emit.c (shared with the instrumenter of gcc's assembly).
 */
#include "timeflow/x64_instrument.h"

#include <string.h>

#include "base/file.h"
#include "nasm/parser.h"
#include "nasm/text.h"
#include "timeflow/x64_emit.h"
#include "timeflow/x64_layout.h"

/* "[...]" of a memory operand, without a size keyword in front. */
static Str bracketed(Str text) {
    size_t open = 0;
    while (open < text.length && text.data[open] != '[') {
        open++;
    }
    size_t close = text.length;
    while (close > open && text.data[close - 1] != ']') {
        close--;
    }
    return str_slice(text, open, close);
}

/* An original line, at its own place. */
static void put_original(TfxWriter *writer, Str text, NasmPosition position) {
    if (writer->line != position.line || !str_equal(writer->file, position.file)) {
        str_builder_append_format(&writer->out, "%%line %d+1 %.*s\n", position.line,
                                  STR_PRINT(position.file));
    }
    str_builder_append(&writer->out, text);
    str_builder_append_char(&writer->out, '\n');
    writer->file = position.file;
    writer->line = position.line + 1;
}

/* Starts added lines, all attributed to `position`. */
static void begin_added(TfxWriter *writer, NasmPosition position) {
    str_builder_append_format(&writer->out, "%%line %d+0 %.*s\n", position.line,
                              STR_PRINT(position.file));
    writer->line = 0;
}

/* ------------------------------------------------------------------ sections and labels */

static bool is_data_section(Str name) {
    static const char *const DATA[] = {
        ".data", ".bss", ".rdata", ".rodata", ".tls", ".pdata", ".xdata", ".idata", ".edata",
        ".reloc", ".CRT", ".tfmap", nullptr,
    };
    for (size_t i = 0; DATA[i] != nullptr; i++) {
        if (str_starts_with(name, str_from_cstr(DATA[i]))) {
            return true;
        }
    }
    return false;
}

static Str first_word(Str text) {
    text = nasm_trim(text);
    size_t end = 0;
    while (end < text.length && !nasm_is_space(text.data[end])) {
        end++;
    }
    return str_slice(text, 0, end);
}

/* Splits "label: instruction" after the label (and its colon). */
static size_t label_end(Str text) {
    size_t at = 0;
    while (at < text.length && nasm_is_space(text.data[at])) {
        at++;
    }
    while (at < text.length && (nasm_is_name_char(text.data[at]) || text.data[at] == '.'
                                || text.data[at] == '$')) {
        at++;
    }
    while (at < text.length && nasm_is_space(text.data[at])) {
        at++;
    }
    if (at < text.length && text.data[at] == ':') {
        at++;
    }
    return at;
}

/* ------------------------------------------------------------------ the unit */

Str tfx_instrument(Arena *arena, const Vec *lines, const TfxOptions *options, TfxStats *stats) {
    memset(stats, 0, sizeof *stats);
    TfxWriter writer;
    tfx_writer_init(&writer, arena, TFX_SYNTAX_NASM);

    NasmLineParser parser;
    nasm_parser_init(&parser, arena);
    TfxCalls calls = { 0 };
    bool in_code = true;
    bool block_pending = true;
    bool frame_pending = false;     /* the marker named a line with no instruction (a label):
                                       the next instruction is the marker */
    bool has_frame = options->frame_file.length > 0;
    str_builder_append(&writer.out, STR_LIT("extern __tf_frame\nextern __tf_painted\n"));

    for (size_t i = 0; i < lines->count; i++) {
        const NasmLine *line = vec_at(lines, i);
        NasmStatement statement = nasm_parse_line(&parser, line);
        const NasmOperation *op = &statement.op;
        bool is_section = str_equal(op->word, STR_LIT("section"))
                          || str_equal(op->word, STR_LIT("segment"));
        if (op->kind == NASM_OP_DIRECTIVE && is_section) {
            in_code = !is_data_section(first_word(op->args));
            block_pending = true;
        }
        bool is_label = statement.label != nullptr && !statement.label->is_special;
        if (is_label && !statement.label->is_local) {
            calls = (TfxCalls){ 0 };
        }
        bool is_marked_line = has_frame && line->site.line == options->frame_line
                              && file_same_path(line->site.file, options->frame_file);
        if (!in_code || op->kind != NASM_OP_INSTRUCTION) {
            frame_pending = frame_pending || (in_code && is_marked_line && stats->frames == 0);
            put_original(&writer, line->text, line->position);
            if (in_code && is_label) {
                block_pending = true;
            }
            if (in_code && (op->kind == NASM_OP_DATA || op->kind == NASM_OP_RESERVE)) {
                block_pending = false;
            }
            if (in_code && op->kind == NASM_OP_UNKNOWN) {
                block_pending = true;
                stats->unseen += 1;
            }
            continue;
        }

        bool is_frame = (is_marked_line || frame_pending) && stats->frames == 0;
        frame_pending = false;
        bool starts_block = block_pending || is_label || is_frame;
        TfxStore store = tfx_classify(op);
        Str text = line->text;
        if (statement.label != nullptr) {
            size_t split = label_end(text);
            put_original(&writer, str_slice(text, 0, split), line->position);
            text = str_slice(text, split, text.length);
        }
        size_t label = writer.instructions++;
        bool has_before = starts_block || store.kind == TFX_STORE_FILL;
        if (has_before) {
            begin_added(&writer, line->position);
            if (is_frame) {
                tfx_add_frame(&writer);
                stats->frames += 1;
            }
            if (starts_block) {
                tfx_add_block(&writer, label);
                stats->blocks += 1;
            }
            if (store.kind == TFX_STORE_FILL) {
                tfx_add_fill(&writer, &store);
                stats->fills += 1;
            }
        }
        put_original(&writer, str_format(arena, "..@tfi%zu: %.*s", label, STR_PRINT(text)),
                     line->position);
        if (store.kind == TFX_STORE_WRITE) {
            begin_added(&writer, line->position);
            tfx_add_write(&writer, &store, bracketed(store.memory->text));
            stats->writes += 1;
        }
        if (tfx_is_painting_call(&calls, op)) {
            begin_added(&writer, line->position);
            tfx_add_painted(&writer);
            stats->paints += 1;
        }
        tfx_count(stats, &store);
        tfx_map_entry(&writer, label, line->site.file, line->site.line,
                      tfx_flags(starts_block, &store, is_frame, op->word));
        block_pending = tfx_ends_block(op->word) || op->times != nullptr;
    }
    tfx_put_map(&writer);
    return str_builder_result(&writer.out);
}
