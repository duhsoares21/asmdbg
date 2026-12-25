/*
 * timeflow/gas_instrument.c — see gas_instrument.h.
 */
#include "timeflow/gas_instrument.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "nasm/parser.h"
#include "nasm/preprocess.h"
#include "timeflow/gas_text.h"
#include "timeflow/x64_emit.h"

typedef enum : uint8_t {
    SECTION_CODE,
    SECTION_DATA,
    SECTION_BSS,
    SECTION_RDATA,
    SECTION_DEBUG,              /* .debug_*: left out of the analysis text */
} SectionKind;

typedef struct {
    Arena *arena;
    TfxWriter writer;
    StrBuilder analysis;
    SectionKind section;
    Map files;                  /* .file number (as text) -> path */
    Str folder;                 /* .file 0's folder: relative paths start there */
    NasmPosition site;          /* of the next instruction (.loc) */
    NasmPosition written;       /* the last %line of the analysis text */
} Unit;

/* ------------------------------------------------------------------ directives */

static SectionKind section_kind(Str name, Str flags) {
    if (str_starts_with(name, STR_LIT(".debug"))) {
        return SECTION_DEBUG;
    }
    size_t at;
    if (str_starts_with(name, STR_LIT(".text")) || str_find(flags, STR_LIT("x"), &at)) {
        return SECTION_CODE;
    }
    if (str_starts_with(name, STR_LIT(".bss"))) {
        return SECTION_BSS;
    }
    if (str_starts_with(name, STR_LIT(".rdata")) || str_starts_with(name, STR_LIT(".rodata"))) {
        return SECTION_RDATA;
    }
    return SECTION_DATA;
}

static const char *const ANALYSIS_SECTIONS[] = {
    [SECTION_CODE] = ".text", [SECTION_DATA] = ".data", [SECTION_BSS] = ".bss",
    [SECTION_RDATA] = ".rdata", [SECTION_DEBUG] = ".debug",
};

static void enter_section(Unit *unit, SectionKind kind) {
    unit->section = kind;
    if (kind != SECTION_DEBUG) {
        str_builder_append_format(&unit->analysis, "section %s\n", ANALYSIS_SECTIONS[kind]);
    }
}

/* .file N "path" or .file N "folder" "path" (.file "name" alone is the COFF record). */
static void read_file(Unit *unit, Str args) {
    Vec words;
    vec_init(&words, unit->arena, sizeof(Str));
    for (size_t i = 0; i < args.length;) {
        while (i < args.length && (args.data[i] == ' ' || args.data[i] == '\t')) {
            i++;
        }
        size_t start = i;
        if (i < args.length && args.data[i] == '"') {
            i++;
            while (i < args.length && args.data[i] != '"') {
                i += args.data[i] == '\\' ? 2 : 1;
            }
            i = i < args.length ? i + 1 : i;
        } else {
            while (i < args.length && args.data[i] != ' ' && args.data[i] != '\t') {
                i++;
            }
        }
        if (i > start) {
            *(Str *)vec_push(&words) = str_slice(args, start, i);
        }
    }
    if (words.count < 2 || ((Str *)vec_at(&words, 0))->data[0] == '"') {
        return;
    }
    Str number = *(Str *)vec_at(&words, 0);
    Str path = gas_unquote(*(Str *)vec_at(&words, words.count >= 3 ? 2 : 1));
    if (words.count >= 3 && str_equal(number, STR_LIT("0"))) {
        unit->folder = gas_unquote(*(Str *)vec_at(&words, 1));
    }
    if (!file_is_absolute(path) && unit->folder.length > 0) {
        path = file_join(unit->arena, unit->folder, path);
    }
    Str *slot = arena_alloc(unit->arena, sizeof *slot);
    *slot = path;
    map_put(&unit->files, number, slot);
}

/* .loc FILE LINE [COLUMN] [...] */
static void read_loc(Unit *unit, Str args) {
    size_t end = 0;
    while (end < args.length && args.data[end] != ' ' && args.data[end] != '\t') {
        end++;
    }
    Str *path = map_get(&unit->files, str_slice(args, 0, end));
    if (path != nullptr) {
        unit->site.file = *path;
        unit->site.line = atoi(str_format(unit->arena, "%.*s",
                                          STR_PRINT(str_slice(args, end, args.length))).data);
    }
}

/* Bytes a data directive takes, for the analysis (0: none or not a data directive). */
static uint64_t data_bytes(Unit *unit, Str name, Str args) {
    static const struct {
        const char *name;
        int bytes;
    } ITEMS[] = {
        { ".byte", 1 }, { ".word", 2 }, { ".short", 2 }, { ".value", 2 }, { ".2byte", 2 },
        { ".long", 4 }, { ".int", 4 }, { ".4byte", 4 }, { ".rva", 4 }, { ".secrel32", 4 },
        { ".single", 4 }, { ".float", 4 }, { ".quad", 8 }, { ".8byte", 8 }, { ".double", 8 },
    };
    for (size_t i = 0; i < sizeof ITEMS / sizeof ITEMS[0]; i++) {
        if (str_equal(name, str_from_cstr(ITEMS[i].name))) {
            return (uint64_t)ITEMS[i].bytes * gas_split(unit->arena, args).count;
        }
    }
    if (str_equal(name, STR_LIT(".ascii"))) {
        return gas_string_bytes(args);
    }
    if (str_equal(name, STR_LIT(".asciz")) || str_equal(name, STR_LIT(".string"))) {
        return gas_string_bytes(args) + gas_split(unit->arena, args).count;
    }
    if (str_equal(name, STR_LIT(".space")) || str_equal(name, STR_LIT(".zero"))
        || str_equal(name, STR_LIT(".skip"))) {
        Vec parts = gas_split(unit->arena, args);
        return parts.count > 0 ? strtoull(str_format(unit->arena, "%.*s",
                                                     STR_PRINT(*(Str *)vec_at(&parts, 0))).data,
                                          nullptr, 0)
                               : 0;
    }
    return 0;
}

/* .lcomm NAME, SIZE[, ALIGN] and .comm NAME, SIZE[, ALIGN]: bss the unit defines. */
static void put_common(Unit *unit, Str args, bool is_global) {
    Vec parts = gas_split(unit->arena, args);
    if (parts.count < 2) {
        return;
    }
    Str name = gas_nasm_name(unit->arena, *(Str *)vec_at(&parts, 0));
    Str size = *(Str *)vec_at(&parts, 1);
    if (is_global) {
        str_builder_append_format(&unit->analysis, "global %.*s\n", STR_PRINT(name));
    }
    str_builder_append_format(&unit->analysis, "[section .bss]\n%.*s: resb %.*s\n",
                              STR_PRINT(name), STR_PRINT(size));
    if (unit->section != SECTION_DEBUG) {
        str_builder_append_format(&unit->analysis, "[section %s]\n",
                                  ANALYSIS_SECTIONS[unit->section]);
    }
}

static void read_directive(Unit *unit, const GasLine *line) {
    Str name = line->name;
    if (str_equal(name, STR_LIT(".file"))) {
        read_file(unit, line->args);
    } else if (str_equal(name, STR_LIT(".loc"))) {
        read_loc(unit, line->args);
    } else if (str_equal(name, STR_LIT(".text"))) {
        enter_section(unit, SECTION_CODE);
    } else if (str_equal(name, STR_LIT(".data"))) {
        enter_section(unit, SECTION_DATA);
    } else if (str_equal(name, STR_LIT(".bss"))) {
        enter_section(unit, SECTION_BSS);
    } else if (str_equal(name, STR_LIT(".section"))) {
        Vec parts = gas_split(unit->arena, line->args);
        Str section = parts.count > 0 ? *(Str *)vec_at(&parts, 0) : (Str){ 0 };
        Str flags = parts.count > 1 ? gas_unquote(*(Str *)vec_at(&parts, 1)) : (Str){ 0 };
        enter_section(unit, section_kind(section, flags));
    } else if (str_equal(name, STR_LIT(".lcomm")) || str_equal(name, STR_LIT(".comm"))) {
        put_common(unit, line->args, str_equal(name, STR_LIT(".comm")));
    } else if (str_equal(name, STR_LIT(".globl")) || str_equal(name, STR_LIT(".global"))) {
        str_builder_append_format(&unit->analysis, "global %.*s\n",
                                  STR_PRINT(gas_nasm_name(unit->arena, line->args)));
    } else if (unit->section != SECTION_CODE && unit->section != SECTION_DEBUG) {
        uint64_t bytes = data_bytes(unit, name, line->args);
        if (bytes > 0) {
            str_builder_append_format(&unit->analysis, "times %llu db 0\n",
                                      (unsigned long long)bytes);
        }
    }
}

/* ------------------------------------------------------------------ the unit */

static void put_line(StrBuilder *out, Str text) {
    str_builder_append(out, text);
    str_builder_append_char(out, '\n');
}

/* A label code may jump to: a function, or .L followed by a number (gcc's own .LFB, .LBB,
   .LVL... only mark places for the debug information and never start a block). */
static bool is_jump_label(Str name) {
    if (!str_starts_with(name, STR_LIT(".L"))) {
        return true;
    }
    return name.length > 2 && name.data[2] >= '0' && name.data[2] <= '9';
}

static void put_analysis_instruction(Unit *unit, Str text) {
    if (unit->written.line != unit->site.line || !str_equal(unit->written.file, unit->site.file)) {
        str_builder_append_format(&unit->analysis, "%%line %d+0 %.*s\n", unit->site.line,
                                  STR_PRINT(unit->site.file));
        unit->written = unit->site;
    }
    str_builder_append_format(&unit->analysis, "    %.*s\n", STR_PRINT(text));
}

TfxGasOutput tfx_instrument_gas(Arena *arena, Str text, Str source, const TfxOptions *options,
                                TfxStats *stats) {
    memset(stats, 0, sizeof *stats);
    Unit unit = { .arena = arena, .section = SECTION_CODE };
    tfx_writer_init(&unit.writer, arena, TFX_SYNTAX_GAS);
    str_builder_init(&unit.analysis, arena);
    map_init(&unit.files, arena);
    unit.site = (NasmPosition){ source, 0 };
    TfxWriter *writer = &unit.writer;
    str_builder_append(&unit.analysis, STR_LIT("section .text\n"));

    NasmLineParser parser;
    nasm_parser_init(&parser, arena);
    TfxCalls calls = { 0 };
    bool block_pending = true;
    bool in_inline_asm = false;
    bool has_frame = options->frame_file.length > 0;
    while (text.length > 0) {
        size_t end = 0;
        while (end < text.length && text.data[end] != '\n') {
            end++;
        }
        GasLine line = gas_read_line(str_slice(text, 0, end));
        text = str_slice(text, end < text.length ? end + 1 : end, text.length);
        if (in_inline_asm || line.kind == GAS_LINE_COMMENT) {
            Str body = str_trim(line.text);
            Str marker = body.length > 0 ? str_slice(body, 1, body.length) : body;
            bool is_comment = body.length > 0 && (body.data[0] == '#' || body.data[0] == '/');
            if (is_comment && str_starts_with(marker, STR_LIT("APP"))) {
                in_inline_asm = true;
                stats->unseen += 1;
            } else if (is_comment && str_starts_with(marker, STR_LIT("NO_APP"))) {
                in_inline_asm = false;
                block_pending = true;
            }
            put_line(&writer->out, line.text);
            continue;
        }
        bool in_code = unit.section == SECTION_CODE;
        if (line.kind == GAS_LINE_DIRECTIVE) {
            read_directive(&unit, &line);
            block_pending = block_pending || unit.section != SECTION_CODE || !in_code;
            put_line(&writer->out, line.text);
            continue;
        }
        if (line.kind == GAS_LINE_LABEL) {
            block_pending = block_pending || (in_code && is_jump_label(line.name));
            if (!str_starts_with(line.name, STR_LIT(".L"))) {
                calls = (TfxCalls){ 0 };
            }
            if (unit.section != SECTION_DEBUG) {
                str_builder_append_format(&unit.analysis, "%.*s:\n",
                                          STR_PRINT(gas_nasm_name(arena, line.name)));
            }
            put_line(&writer->out, line.text);
            continue;
        }
        if (line.kind != GAS_LINE_INSTRUCTION || !in_code) {
            put_line(&writer->out, line.text);
            continue;
        }

        GasInstruction instruction = gas_translate(arena, line.text, false);
        NasmLine nasm_line = { .text = instruction.nasm, .position = unit.site,
                               .site = unit.site };
        NasmStatement statement = nasm_parse_line(&parser, &nasm_line);
        const NasmOperation *op = &statement.op;
        if (op->kind != NASM_OP_INSTRUCTION) {
            put_line(&writer->out, line.text);
            block_pending = true;
            stats->unseen += 1;
            continue;
        }
        bool is_frame = has_frame && stats->frames == 0 && unit.site.line == options->frame_line
                        && file_same_path(unit.site.file, options->frame_file);
        bool starts_block = block_pending || is_frame;
        TfxStore store = tfx_classify(op);
        size_t label = writer->instructions++;
        if (is_frame) {
            tfx_add_frame(writer);
            stats->frames += 1;
        }
        if (starts_block) {
            tfx_add_block(writer, label);
            stats->blocks += 1;
        }
        if (store.kind == TFX_STORE_FILL) {
            tfx_add_fill(writer, &store);
            stats->fills += 1;
        }
        str_builder_append_format(&writer->out, ".Ltfi%zu:\n", label);
        put_line(&writer->out, line.text);
        if (store.kind == TFX_STORE_WRITE) {
            Str operand = *(Str *)vec_at(&instruction.operands, store.memory_index);
            tfx_add_write(writer, &store, gas_address(operand));
            stats->writes += 1;
        }
        if (tfx_is_painting_call(&calls, op)) {
            tfx_add_painted(writer);
            stats->paints += 1;
        }
        tfx_count(stats, &store);
        tfx_map_entry(writer, label, unit.site.file, unit.site.line,
                      tfx_flags(starts_block, &store, is_frame, op->word));
        put_analysis_instruction(&unit, gas_translate(arena, line.text, true).nasm);
        block_pending = tfx_ends_block(op->word);
    }
    tfx_put_map(writer);
    return (TfxGasOutput){ .assembly = str_builder_result(&writer->out),
                           .analysis = str_builder_result(&unit.analysis) };
}
