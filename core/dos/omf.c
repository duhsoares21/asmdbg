/*
 * dos/omf.c — reading OMF objects and linking them into an MZ program. See omf.h.
 */
#include "dos/omf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "dos/mz.h"

/* ------------------------------------------------------------------ text helpers */

/* The file name at the end of a path (either separator, as on Windows). */
static Str path_name(Str path) {
    size_t start = path.length;
    while (start > 0 && path.data[start - 1] != '\\' && path.data[start - 1] != '/') {
        start -= 1;
    }
    return str_slice(path, start, path.length);
}

/* OMF names are bytes; like the Python linker, they are read as Latin-1. */
static Str latin1_to_utf8(Arena *arena, const uint8_t *bytes, size_t length) {
    StrBuilder builder;
    str_builder_init(&builder, arena);
    for (size_t i = 0; i < length; i++) {
        str_builder_append_utf8(&builder, bytes[i]);
    }
    return str_builder_result(&builder);
}

/* Capitals, for matching segment, class and group names. Besides ASCII this covers the
   Latin-1 letters C3 A0..C3 BE in UTF-8 (a with grave..thorn, but not the division sign).
   The three Latin-1 letters whose capital lies outside Latin-1 (sharp s, micro sign,
   y with diaeresis) stay as they are. */
static Str upper_name(Arena *arena, Str name) {
    char *upper = arena_alloc(arena, name.length + 1);
    for (size_t i = 0; i < name.length; i++) {
        unsigned char c = (unsigned char)name.data[i];
        bool after_c3 = i > 0 && (unsigned char)name.data[i - 1] == 0xC3;
        if (c >= 'a' && c <= 'z') {
            c = (unsigned char)(c - 0x20);
        } else if (after_c3 && c >= 0xA0 && c <= 0xBE && c != 0xB7) {
            c = (unsigned char)(c - 0x20);
        }
        upper[i] = (char)c;
    }
    return (Str){ upper, name.length };
}

static size_t character_count(Str text) {
    size_t count = 0;
    for (size_t i = 0; i < text.length; i++) {
        if (((unsigned char)text.data[i] & 0xC0) != 0x80) {
            count += 1;
        }
    }
    return count;
}

/* `text` left-aligned in `width` characters, as Python's {text:<width}. */
static void append_padded(StrBuilder *out, Str text, size_t width) {
    str_builder_append(out, text);
    for (size_t count = character_count(text); count < width; count++) {
        str_builder_append_char(out, ' ');
    }
}

/* Hexadecimal in capitals, zero-padded to `width` with the sign counted in the width, as
   Python's {value:0{width}X}. */
static void append_hex(StrBuilder *out, int64_t value, int width) {
    if (value < 0) {
        str_builder_append_format(out, "-%0*llX", width > 1 ? width - 1 : 0,
                                  (unsigned long long)-value);
    } else {
        str_builder_append_format(out, "%0*llX", width, (unsigned long long)value);
    }
}

/* value // 256 rounded down, as Python's >> 8 on a negative number. */
static int64_t high_byte_of(int64_t value) {
    int64_t quotient = value / 256;
    if (value % 256 < 0) {
        quotient -= 1;
    }
    return quotient;
}

static int compare_text(Str a, Str b) {
    size_t common = a.length < b.length ? a.length : b.length;
    int order = memcmp(a.data, b.data, common);
    if (order != 0) {
        return order;
    }
    return a.length < b.length ? -1 : a.length > b.length ? 1 : 0;
}

/* ------------------------------------------------------------------ reading records */

typedef struct {
    const uint8_t *data;
    size_t length;
    size_t at;
    bool big;                   /* 32-bit form of the record: offsets have 4 bytes */
    bool failed;                /* read past the end, or an index that does not exist */
} RecordReader;

static bool reader_more(const RecordReader *reader) {
    return !reader->failed && reader->at < reader->length;
}

static void reader_fail(RecordReader *reader) {
    reader->failed = true;
    reader->at = reader->length;
}

static uint8_t read_u8(RecordReader *reader) {
    if (reader->at >= reader->length) {
        reader_fail(reader);
        return 0;
    }
    return reader->data[reader->at++];
}

static uint16_t read_u16(RecordReader *reader) {
    uint16_t low = read_u8(reader);
    return (uint16_t)(low | read_u8(reader) << 8);
}

static uint32_t read_u32(RecordReader *reader) {
    uint32_t low = read_u16(reader);
    return low | (uint32_t)read_u16(reader) << 16;
}

static uint32_t read_offset(RecordReader *reader) {
    return reader->big ? read_u32(reader) : read_u16(reader);
}

/* An index: one byte, or two when the first has its high bit set. */
static uint16_t read_index(RecordReader *reader) {
    uint16_t value = read_u8(reader);
    if (value & 0x80) {
        value = (uint16_t)((value & 0x7F) << 8 | read_u8(reader));
    }
    return value;
}

static Str read_name(Arena *arena, RecordReader *reader) {
    size_t length = read_u8(reader);
    if (reader->at + length > reader->length) {
        reader_fail(reader);
        return STR_LIT("");
    }
    Str name = latin1_to_utf8(arena, reader->data + reader->at, length);
    reader->at += length;
    return name;
}

static uint64_t read_rest(RecordReader *reader, Str *bytes) {
    *bytes = (Str){ (const char *)reader->data + reader->at, reader->length - reader->at };
    reader->at = reader->length;
    return bytes->length;
}

typedef struct {
    Arena *arena;
    DosOmfModule *module;
    Map public_index;               /* name -> index + 1 in module->publics */
    DosOmfReference frame_threads[4];
    DosOmfReference target_threads[4];
    bool has_data;                  /* a LEDATA or LIDATA came before */
    uint16_t data_segment;
    uint64_t data_offset;
    bool finished;                  /* MODEND */
    Error *error;
} ObjectReader;

static Str lookup_lname(ObjectReader *object, RecordReader *reader, uint16_t index) {
    if (index >= object->module->lnames.count) {
        reader_fail(reader);
        return STR_LIT("");
    }
    return *(Str *)vec_at(&object->module->lnames, index);
}

static const uint32_t SEGMENT_ALIGNMENTS[8] = { 0, 1, 2, 16, 256, 4, 4096, 16 };

static bool read_segdef(ObjectReader *object, RecordReader *reader) {
    uint8_t acbp = read_u8(reader);
    uint8_t alignment = acbp >> 5;
    if (alignment == 0) {           /* frame number and offset of an absolute segment */
        [[maybe_unused]] uint16_t frame = read_u16(reader);
        [[maybe_unused]] uint8_t offset = read_u8(reader);
    }
    uint64_t length = read_offset(reader);
    if ((acbp & 2) && length == 0) {    /* "big": the whole 64 KiB (or 4 GiB) */
        length = reader->big ? (uint64_t)1 << 32 : 0x10000;
    }
    Str name = lookup_lname(object, reader, read_index(reader));
    Str class_name = lookup_lname(object, reader, read_index(reader));
    [[maybe_unused]] uint16_t overlay = read_index(reader);
    if (reader->failed) {
        return true;
    }
    if (alignment == 0) {
        error_set(object->error,
                  "%.*s: segmento absoluto %.*s (absolute=) nao suportado pelo linker do asmdbg; "
                  "para acessar um endereco fixo, carregue o segmento num registrador "
                  "(mov ax, 0B800h / mov es, ax)",
                  STR_PRINT(path_name(object->module->path)), STR_PRINT(name));
        return false;
    }
    DosOmfSegment *segment = vec_push(&object->module->segments);
    *segment = (DosOmfSegment){
        .name = name,
        .class_name = class_name,
        .align = SEGMENT_ALIGNMENTS[alignment],
        .combine = (acbp >> 2) & 7,
        .length = length,
        .use32 = acbp & 1,
    };
    return true;
}

static void read_grpdef(ObjectReader *object, RecordReader *reader) {
    DosOmfGroup group = { .name = lookup_lname(object, reader, read_index(reader)) };
    vec_init(&group.members, object->arena, sizeof(uint16_t));
    while (reader_more(reader)) {
        if (read_u8(reader) == 0xFF) {      /* a segment index follows */
            *(uint16_t *)vec_push(&group.members) = read_index(reader);
        }
    }
    *(DosOmfGroup *)vec_push(&object->module->groups) = group;
}

static void read_extdef(ObjectReader *object, RecordReader *reader) {
    while (reader_more(reader)) {
        *(Str *)vec_push(&object->module->externs) = read_name(object->arena, reader);
        [[maybe_unused]] uint16_t type = read_index(reader);
    }
}

/* A COMDEF length: one byte below 80h, or a prefix saying how many bytes follow. */
static uint64_t read_common_length(RecordReader *reader) {
    uint8_t first = read_u8(reader);
    if (first < 0x80) {
        return first;
    }
    int size = first == 0x81 ? 2 : first == 0x84 ? 3 : first == 0x88 ? 4 : 0;
    if (size == 0) {
        reader_fail(reader);
        return 0;
    }
    uint64_t value = 0;
    for (int i = 0; i < size; i++) {
        value |= (uint64_t)read_u8(reader) << (8 * i);
    }
    return value;
}

static void read_comdef(ObjectReader *object, RecordReader *reader) {
    while (reader_more(reader)) {
        Str name = read_name(object->arena, reader);
        [[maybe_unused]] uint16_t type = read_index(reader);
        uint8_t kind = read_u8(reader);
        uint64_t size = read_common_length(reader);
        if (kind == 0x61) {                 /* far: element count times element size */
            size *= read_common_length(reader);
        }
        *(DosOmfCommon *)vec_push(&object->module->commons) = (DosOmfCommon){ name, size };
        *(Str *)vec_push(&object->module->externs) = name;
    }
}

static void read_pubdef(ObjectReader *object, RecordReader *reader) {
    uint16_t group = read_index(reader);
    uint16_t segment = read_index(reader);
    if (group == 0 && segment == 0) {
        [[maybe_unused]] uint16_t frame = read_u16(reader);
    }
    while (reader_more(reader)) {
        Str name = read_name(object->arena, reader);
        uint64_t offset = read_offset(reader);
        [[maybe_unused]] uint16_t type = read_index(reader);
        DosOmfPublic definition = { name, group, segment, offset };
        /* A name defined twice in one object keeps its first place and its last value. */
        uintptr_t index = (uintptr_t)map_get(&object->public_index, name);
        if (index != 0) {
            *(DosOmfPublic *)vec_at(&object->module->publics, index - 1) = definition;
        } else {
            *(DosOmfPublic *)vec_push(&object->module->publics) = definition;
            map_put(&object->public_index, name,
                    (void *)(uintptr_t)object->module->publics.count);
        }
    }
}

static void add_data(ObjectReader *object, uint16_t segment, uint64_t offset, Str bytes) {
    *(DosOmfData *)vec_push(&object->module->data) = (DosOmfData){ segment, offset, bytes };
    object->has_data = true;
    object->data_segment = segment;
    object->data_offset = offset;
}

constexpr size_t LIDATA_LIMIT = 16u << 20;
constexpr int LIDATA_MAX_DEPTH = 64;

/* One LIDATA block: a repeat count, then either bytes or nested blocks. */
static void read_iterated_block(RecordReader *reader, Vec *bytes, int depth) {
    if (depth > LIDATA_MAX_DEPTH) {
        reader_fail(reader);
        return;
    }
    uint64_t repeat = read_offset(reader);
    uint16_t block_count = read_u16(reader);
    size_t start = bytes->count;
    if (block_count == 0) {
        uint8_t size = read_u8(reader);
        for (int i = 0; i < size && !reader->failed; i++) {
            *(uint8_t *)vec_push(bytes) = read_u8(reader);
        }
    } else {
        for (int i = 0; i < block_count && !reader->failed; i++) {
            read_iterated_block(reader, bytes, depth + 1);
        }
    }
    size_t block_size = bytes->count - start;
    if (repeat == 0) {
        bytes->count = start;
        return;
    }
    if (block_size != 0 && (repeat > LIDATA_LIMIT || start + block_size * repeat > LIDATA_LIMIT)) {
        reader_fail(reader);
        return;
    }
    for (uint64_t copy = 1; copy < repeat; copy++) {
        for (size_t i = 0; i < block_size; i++) {
            uint8_t value = ((uint8_t *)bytes->items)[start + i];
            *(uint8_t *)vec_push(bytes) = value;
        }
    }
}

static void read_lidata(ObjectReader *object, RecordReader *reader) {
    uint16_t segment = read_index(reader);
    uint64_t offset = read_offset(reader);
    Vec bytes;
    vec_init(&bytes, object->arena, 1);
    while (reader_more(reader)) {
        read_iterated_block(reader, &bytes, 0);
    }
    add_data(object, segment, offset, (Str){ bytes.items, bytes.count });
}

static bool read_fixupp(ObjectReader *object, RecordReader *reader) {
    while (reader_more(reader)) {
        uint8_t first = read_u8(reader);
        if (!(first & 0x80)) {              /* THREAD: remembers a frame or target */
            uint8_t method = (first >> 2) & 7;
            DosOmfReference thread = { method, method < 3 ? read_index(reader) : 0 };
            if (first & 0x40) {
                object->frame_threads[first & 3] = thread;
            } else {
                object->target_threads[first & 3] = thread;
            }
            continue;
        }
        uint16_t locat = (uint16_t)(first << 8 | read_u8(reader));
        DosOmfFixup fixup = {
            .location_offset = locat & 0x3FF,
            .location = (locat >> 10) & 0xF,
            .segment_relative = locat & 0x4000,
        };
        uint8_t fix_data = read_u8(reader);
        if (fix_data & 0x80) {
            fixup.frame = object->frame_threads[(fix_data >> 4) & 3];
        } else {
            uint8_t method = (fix_data >> 4) & 7;
            fixup.frame = (DosOmfReference){ method, method < 3 ? read_index(reader) : 0 };
        }
        if (fix_data & 0x08) {
            fixup.target = object->target_threads[fix_data & 3];
            fixup.target.method &= 3;
        } else {
            fixup.target = (DosOmfReference){ fix_data & 3, read_index(reader) };
        }
        fixup.displacement = (fix_data & 0x04) ? 0 : read_offset(reader);
        if (!object->has_data) {
            error_set(object->error, "%.*s: FIXUPP sem registro de dados antes",
                      STR_PRINT(object->module->path));
            return false;
        }
        fixup.data_offset = object->data_offset;
        fixup.segment = object->data_segment;
        *(DosOmfFixup *)vec_push(&object->module->fixups) = fixup;
    }
    return true;
}

static void read_modend(ObjectReader *object, RecordReader *reader) {
    object->finished = true;
    if (!reader_more(reader)) {
        return;
    }
    uint8_t attributes = read_u8(reader);
    if (!(attributes & 0x40)) {             /* no start address */
        return;
    }
    DosOmfModule *module = object->module;
    uint8_t end_data = read_u8(reader);
    uint8_t frame_method = (end_data >> 4) & 7;
    module->start_frame = (DosOmfReference){ frame_method,
                                             frame_method < 3 ? read_index(reader) : 0 };
    module->start_target = (DosOmfReference){ end_data & 3, read_index(reader) };
    module->start_displacement = (end_data & 0x04) ? 0 : read_offset(reader);
    module->has_start = true;
}

/* Reads one record's body; false with the error set when the object cannot be linked. */
static bool read_record(ObjectReader *object, RecordReader *reader, uint8_t type) {
    DosOmfModule *module = object->module;
    switch (type) {
    case 0x80:                              /* THEADR */
        module->name = read_name(object->arena, reader);
        return true;
    case 0x96:                              /* LNAMES */
        while (reader_more(reader)) {
            *(Str *)vec_push(&module->lnames) = read_name(object->arena, reader);
        }
        return true;
    case 0x98:                              /* SEGDEF */
        return read_segdef(object, reader);
    case 0x9A:                              /* GRPDEF */
        read_grpdef(object, reader);
        return true;
    case 0x8C:                              /* EXTDEF */
    case 0xB4:                              /* LEXTDEF */
        read_extdef(object, reader);
        return true;
    case 0xB0:                              /* COMDEF */
        read_comdef(object, reader);
        return true;
    case 0x90:                              /* PUBDEF */
    case 0xB6:                              /* LPUBDEF */
        read_pubdef(object, reader);
        return true;
    case 0xA0: {                            /* LEDATA */
        uint16_t segment = read_index(reader);
        uint64_t offset = read_offset(reader);
        Str bytes;
        read_rest(reader, &bytes);
        add_data(object, segment, offset, bytes);
        return true;
    }
    case 0xA2:                              /* LIDATA */
        read_lidata(object, reader);
        return true;
    case 0x9C:                              /* FIXUPP */
        return read_fixupp(object, reader);
    case 0x8A:                              /* MODEND */
        read_modend(object, reader);
        return true;
    default:                                /* COMENT and the rest: nothing to link */
        return true;
    }
}

static void module_init(Arena *arena, DosOmfModule *module, Str path) {
    *module = (DosOmfModule){ .path = str_copy(arena, path), .name = STR_LIT("") };
    vec_init(&module->lnames, arena, sizeof(Str));
    vec_init(&module->segments, arena, sizeof(DosOmfSegment));
    vec_init(&module->groups, arena, sizeof(DosOmfGroup));
    vec_init(&module->externs, arena, sizeof(Str));
    vec_init(&module->publics, arena, sizeof(DosOmfPublic));
    vec_init(&module->data, arena, sizeof(DosOmfData));
    vec_init(&module->fixups, arena, sizeof(DosOmfFixup));
    vec_init(&module->commons, arena, sizeof(DosOmfCommon));
    /* OMF counts names, segments, groups and externals from 1. */
    *(Str *)vec_push(&module->lnames) = STR_LIT("");
    vec_push(&module->segments);
    vec_push(&module->groups);
    *(Str *)vec_push(&module->externs) = STR_LIT("");
}

bool dos_omf_read(Arena *arena, const uint8_t *data, size_t length, Str path,
                  DosOmfModule *module, Error *error) {
    module_init(arena, module, path);
    ObjectReader object = { .arena = arena, .module = module, .error = error };
    map_init(&object.public_index, arena);
    size_t at = 0;
    while (at + 3 <= length && !object.finished) {
        uint8_t type = data[at];
        size_t record_length = (size_t)(data[at + 1] | data[at + 2] << 8);
        size_t body_start = at + 3;
        size_t body_end = record_length > 0 ? body_start + record_length - 1 : body_start;
        if (body_end > length) {
            body_end = length;
        }
        RecordReader reader = {
            .data = data + body_start,
            .length = body_end > body_start ? body_end - body_start : 0,
            .big = type & 1,
        };
        if (!read_record(&object, &reader, type & ~1)) {
            return false;
        }
        if (reader.failed) {
            error_set(error, "%.*s: objeto OMF truncado ou invalido (registro %02Xh no byte %zu)",
                      STR_PRINT(path_name(path)), type, at);
            return false;
        }
        at = body_start + record_length;
    }
    return true;
}

/* ------------------------------------------------------------------ describing objects */

static const char *combine_name(uint8_t combine) {
    switch (combine) {
    case 0:
        return "private";
    case 2:
    case 4:
    case 7:
        return "public";
    case 5:
        return "stack";
    case 6:
        return "common";
    default:
        return nullptr;
    }
}

static Str segment_name(const DosOmfModule *module, uint16_t index) {
    if (index == 0 || index >= module->segments.count) {
        return STR_LIT("?");
    }
    return ((DosOmfSegment *)vec_at(&module->segments, index))->name;
}

static bool is_common(const DosOmfModule *module, Str name) {
    for (size_t i = 0; i < module->commons.count; i++) {
        if (str_equal(((DosOmfCommon *)vec_at(&module->commons, i))->name, name)) {
            return true;
        }
    }
    return false;
}

static int compare_publics_by_name(const void *a, const void *b) {
    return compare_text(((const DosOmfPublic *)a)->name, ((const DosOmfPublic *)b)->name);
}

static void describe_segments(StrBuilder *out, const DosOmfModule *module) {
    str_builder_append(out, STR_LIT("\nsegmentos:"));
    for (size_t k = 1; k < module->segments.count; k++) {
        const DosOmfSegment *segment = vec_at(&module->segments, k);
        str_builder_append_format(out, "\n  %zu. ", k);
        append_padded(out, segment->name, 16);
        str_builder_append(out, STR_LIT(" classe="));
        append_padded(out, segment->class_name.length > 0 ? segment->class_name : STR_LIT("-"),
                      10);
        str_builder_append_char(out, ' ');
        const char *combine = combine_name(segment->combine);
        Str combine_text = combine != nullptr ? str_from_cstr(combine)
                                              : str_format(out->arena, "%d", segment->combine);
        append_padded(out, combine_text, 8);
        str_builder_append_format(out, " align=%-4u %llu bytes%s", segment->align,
                                  (unsigned long long)segment->length,
                                  segment->use32 ? " use32" : "");
    }
    for (size_t k = 1; k < module->groups.count; k++) {
        const DosOmfGroup *group = vec_at(&module->groups, k);
        str_builder_append_format(out, "\ngrupo %.*s: ", STR_PRINT(group->name));
        for (size_t i = 0; i < group->members.count; i++) {
            if (i > 0) {
                str_builder_append(out, STR_LIT(", "));
            }
            str_builder_append(out, segment_name(module, *(uint16_t *)vec_at(&group->members, i)));
        }
    }
}

static void describe_symbols(StrBuilder *out, const DosOmfModule *module) {
    if (module->publics.count > 0) {
        size_t count = module->publics.count;
        DosOmfPublic *sorted = arena_alloc(out->arena, count * sizeof *sorted);
        memcpy(sorted, module->publics.items, count * sizeof *sorted);
        qsort(sorted, count, sizeof *sorted, compare_publics_by_name);
        str_builder_append(out, STR_LIT("\npublicos:"));
        for (size_t i = 0; i < count; i++) {
            str_builder_append(out, STR_LIT("\n  "));
            append_padded(out, sorted[i].name, 24);
            str_builder_append_char(out, ' ');
            str_builder_append(out, sorted[i].segment != 0
                                        ? segment_name(module, sorted[i].segment)
                                        : STR_LIT("(absoluto)"));
            str_builder_append_char(out, ':');
            append_hex(out, (int64_t)sorted[i].offset, 4);
        }
    }
    bool first = true;
    for (size_t k = 1; k < module->externs.count; k++) {
        Str name = *(Str *)vec_at(&module->externs, k);
        if (name.length == 0 || is_common(module, name)) {
            continue;
        }
        str_builder_append(out, first ? STR_LIT("\nexternos: ") : STR_LIT(", "));
        str_builder_append(out, name);
        first = false;
    }
    for (size_t i = 0; i < module->commons.count; i++) {
        const DosOmfCommon *common = vec_at(&module->commons, i);
        str_builder_append(out, i == 0 ? STR_LIT("\ncomuns: ") : STR_LIT(", "));
        str_builder_append_format(out, "%.*s (%llu bytes)", STR_PRINT(common->name),
                                  (unsigned long long)common->size);
    }
}

Str dos_omf_describe(Arena *arena, const DosOmfModule *module) {
    StrBuilder out;
    str_builder_init(&out, arena);
    Str name = module->name.length > 0 ? module->name : path_name(module->path);
    str_builder_append_format(&out, "modulo: %.*s", STR_PRINT(name));
    describe_segments(&out, module);
    describe_symbols(&out, module);
    size_t data_bytes = 0;
    for (size_t i = 0; i < module->data.count; i++) {
        data_bytes += ((DosOmfData *)vec_at(&module->data, i))->bytes.length;
    }
    str_builder_append_format(&out, "\ndados: %zu bytes em %zu registros; %zu correcoes",
                              data_bytes, module->data.count, module->fixups.count);
    str_builder_append_format(&out, "\nponto de entrada (..start): %s",
                              module->has_start ? "sim" : "nao");
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ linking */

typedef struct {
    DosOmfOutputSegment segment;    /* size grows as contributions are placed */
    Str key_name;                   /* name and class in capitals */
    Str key_class;
    bool joinable;                  /* later contributions with the same key join it */
} OutputSegment;

/* Where one SEGDEF of one object goes. */
typedef struct {
    int output;                     /* -1: entry 0, which is no segment */
    uint64_t offset;                /* within the output segment */
} Part;

typedef struct {
    Str name;                       /* in capitals */
    bool *members;                  /* by output segment */
    uint64_t frame;
} LinkGroup;

typedef struct {
    Str name;
    uint64_t linear;
    uint64_t frame;
} LinkSymbol;

typedef struct {
    Str name;
    int output;
    uint64_t at;
} CommonPlace;

typedef struct {
    Arena *arena;
    const DosOmfModule *modules;
    int module_count;
    Vec outputs;                    /* OutputSegment, in the order they first appear */
    Part **parts;                   /* [module][SEGDEF index] */
    Vec groups;                     /* LinkGroup, in the order they first appear */
    Map group_index;                /* name -> index + 1 */
    Vec symbols;                    /* LinkSymbol: public symbols, then common variables */
    Map symbol_index;               /* name -> index + 1 */
    Vec commons;                    /* CommonPlace */
    Map common_index;
    uint8_t *image;
    uint64_t total;
    uint64_t filled;
    Vec relocations;                /* DosMzRelocation */
    Vec warnings;                   /* Str */
    Error *error;
} Linker;

[[gnu::format(printf, 2, 3)]]
static void warn(Linker *linker, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    char message[1024];
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);
    *(Str *)vec_push(&linker->warnings) = str_copy(linker->arena, str_from_cstr(message));
}

static OutputSegment *output_at(const Linker *linker, int index) {
    return vec_at(&linker->outputs, (size_t)index);
}

static int find_joinable(const Linker *linker, Str key_name, Str key_class) {
    for (size_t i = 0; i < linker->outputs.count; i++) {
        const OutputSegment *output = vec_at(&linker->outputs, i);
        if (output->joinable && str_equal(output->key_name, key_name)
            && str_equal(output->key_class, key_class)) {
            return (int)i;
        }
    }
    return -1;
}

static int add_output(Linker *linker, Str name, Str class_name, uint8_t combine, uint32_t align,
                      bool use32, bool joinable) {
    OutputSegment *output = vec_push(&linker->outputs);
    *output = (OutputSegment){
        .segment = { .name = name, .class_name = class_name, .combine = combine,
                     .align = align, .use32 = use32 },
        .key_name = upper_name(linker->arena, name),
        .key_class = upper_name(linker->arena, class_name),
        .joinable = joinable,
    };
    return (int)linker->outputs.count - 1;
}

/* Gives every SEGDEF an output segment: the one it joins, or a new one. */
static void collect_segments(Linker *linker) {
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        size_t count = module->segments.count;
        linker->parts[m] = arena_alloc(linker->arena, count * sizeof(Part));
        linker->parts[m][0] = (Part){ .output = -1 };
        for (size_t s = 1; s < count; s++) {
            const DosOmfSegment *definition = vec_at(&module->segments, s);
            int output = -1;
            if (definition->combine != 0) {
                output = find_joinable(linker, upper_name(linker->arena, definition->name),
                                       upper_name(linker->arena, definition->class_name));
            }
            if (output < 0) {
                output = add_output(linker, definition->name, definition->class_name,
                                    definition->combine,
                                    definition->align > 1 ? definition->align : 1,
                                    definition->use32, definition->combine != 0);
            }
            OutputSegment *segment = output_at(linker, output);
            if (definition->align > segment->segment.align) {
                segment->segment.align = definition->align;
            }
            linker->parts[m][s] = (Part){ .output = output };
        }
        if (module->commons.count > 0) {        /* common variables: a BSS segment of their own */
            int output = find_joinable(linker, STR_LIT("C_COMMON"), STR_LIT("BSS"));
            if (output < 0) {
                add_output(linker, STR_LIT("c_common"), STR_LIT("BSS"), 2, 2, false, true);
            }
        }
    }
}

/* Places each contribution within its output segment, then the common variables. */
static void place_contributions(Linker *linker) {
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t s = 1; s < module->segments.count; s++) {
            const DosOmfSegment *definition = vec_at(&module->segments, s);
            Part *part = &linker->parts[m][s];
            DosOmfOutputSegment *segment = &output_at(linker, part->output)->segment;
            if (segment->combine == 6) {        /* common: contributions overlap */
                part->offset = 0;
                if (definition->length > segment->size) {
                    segment->size = definition->length;
                }
                continue;
            }
            uint64_t align = definition->align > 1 ? definition->align : 1;
            uint64_t offset = (segment->size + align - 1) / align * align;
            part->offset = offset;
            segment->size = offset + definition->length;
        }
    }
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t i = 0; i < module->commons.count; i++) {
            const DosOmfCommon *common = vec_at(&module->commons, i);
            if (map_get(&linker->common_index, common->name) != nullptr) {
                continue;
            }
            int output = find_joinable(linker, STR_LIT("C_COMMON"), STR_LIT("BSS"));
            DosOmfOutputSegment *segment = &output_at(linker, output)->segment;
            uint64_t at = (segment->size + 1) / 2 * 2;
            *(CommonPlace *)vec_push(&linker->commons) = (CommonPlace){ common->name, output, at };
            map_put(&linker->common_index, common->name,
                    (void *)(uintptr_t)linker->commons.count);
            segment->size = at + common->size;
        }
    }
}

/* Where a segment goes in the image: stack segments last, BSS just before them, the rest
   by class, in the order classes first appear. */
typedef struct {
    bool is_stack;
    bool is_bss;
    int class_rank;
} ImageRank;

static bool ranks_before(ImageRank a, ImageRank b) {
    if (a.is_stack != b.is_stack) {
        return b.is_stack;
    }
    if (a.is_bss != b.is_bss) {
        return b.is_bss;
    }
    return a.class_rank < b.class_rank;
}

/* The output indexes in image order. */
static int *image_order(Linker *linker) {
    size_t count = linker->outputs.count;
    ImageRank *ranks = arena_alloc(linker->arena, (count + 1) * sizeof *ranks);
    int *order = arena_alloc(linker->arena, (count + 1) * sizeof *order);
    for (size_t i = 0; i < count; i++) {
        const OutputSegment *output = output_at(linker, (int)i);
        int class_rank = (int)i;
        for (size_t j = 0; j < i; j++) {
            if (str_equal(output_at(linker, (int)j)->key_class, output->key_class)) {
                class_rank = ranks[j].class_rank;
                break;
            }
        }
        ranks[i] = (ImageRank){ output->segment.combine == 5,
                                str_equal(output->key_class, STR_LIT("BSS")), class_rank };
    }
    /* Insertion sort: stable, so segments of one class keep their order. */
    for (size_t i = 0; i < count; i++) {
        size_t j = i;
        while (j > 0 && ranks_before(ranks[i], ranks[order[j - 1]])) {
            order[j] = order[j - 1];
            j -= 1;
        }
        order[j] = (int)i;
    }
    return order;
}

static void place_segments(Linker *linker, const int *order) {
    uint64_t position = 0;
    for (size_t i = 0; i < linker->outputs.count; i++) {
        DosOmfOutputSegment *segment = &output_at(linker, order[i])->segment;
        uint64_t align = segment->align > 0 ? segment->align : 16;
        position = (position + align - 1) / align * align;
        segment->start = position;
        position += segment->size;
        if (segment->size > 0x10000 && !segment->use32) {
            warn(linker, "segmento %.*s com %llu bytes: passa de 64 KiB",
                 STR_PRINT(segment->name), (unsigned long long)segment->size);
        }
    }
    linker->total = position;
}

static uint64_t output_frame(const Linker *linker, int output) {
    return output_at(linker, output)->segment.start >> 4;
}

static bool invalid_index(Linker *linker, const DosOmfModule *module, const char *what,
                          unsigned index) {
    error_set(linker->error, "%.*s: indice de %s invalido (%u)", STR_PRINT(path_name(module->path)),
              what, index);
    return false;
}

/* The output segment of SEGDEF `index` of module `m`. */
static bool segment_part(Linker *linker, int m, unsigned index, const Part **part) {
    const DosOmfModule *module = &linker->modules[m];
    if (index == 0 || index >= module->segments.count) {
        return invalid_index(linker, module, "segmento", index);
    }
    *part = &linker->parts[m][index];
    return true;
}

static uint64_t part_linear(const Linker *linker, const Part *part) {
    return output_at(linker, part->output)->segment.start + part->offset;
}

static LinkGroup *group_named(Linker *linker, Str upper) {
    uintptr_t index = (uintptr_t)map_get(&linker->group_index, upper);
    return index != 0 ? vec_at(&linker->groups, index - 1) : nullptr;
}

/* Groups: a group's frame is that of its first segment in the image. Common variables join
   DGROUP when it exists, as the Microsoft LINK does. */
static bool collect_groups(Linker *linker) {
    size_t output_count = linker->outputs.count;
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t g = 1; g < module->groups.count; g++) {
            const DosOmfGroup *definition = vec_at(&module->groups, g);
            Str upper = upper_name(linker->arena, definition->name);
            LinkGroup *group = group_named(linker, upper);
            if (group == nullptr) {
                group = vec_push(&linker->groups);
                group->name = upper;
                group->members = arena_alloc(linker->arena, output_count + 1);
                memset(group->members, 0, output_count + 1);
                map_put(&linker->group_index, upper, (void *)(uintptr_t)linker->groups.count);
            }
            for (size_t i = 0; i < definition->members.count; i++) {
                const Part *part;
                if (!segment_part(linker, m, *(uint16_t *)vec_at(&definition->members, i),
                                  &part)) {
                    return false;
                }
                group->members[part->output] = true;
            }
        }
    }
    LinkGroup *dgroup = group_named(linker, STR_LIT("DGROUP"));
    int common = find_joinable(linker, STR_LIT("C_COMMON"), STR_LIT("BSS"));
    if (dgroup != nullptr && common >= 0) {
        dgroup->members[common] = true;
    }
    for (size_t g = 0; g < linker->groups.count; g++) {
        LinkGroup *group = vec_at(&linker->groups, g);
        bool any = false;
        uint64_t lowest = 0;
        uint64_t highest = 0;
        for (size_t i = 0; i < output_count; i++) {
            if (!group->members[i]) {
                continue;
            }
            const DosOmfOutputSegment *segment = &output_at(linker, (int)i)->segment;
            if (!any || segment->start < lowest) {
                lowest = segment->start;
            }
            if (!any || segment->start + segment->size > highest) {
                highest = segment->start + segment->size;
            }
            any = true;
        }
        group->frame = any ? lowest >> 4 : 0;
        uint64_t span = any ? highest - (group->frame << 4) : 0;
        if (span > 0x10000) {
            warn(linker, "grupo %.*s com %llu bytes: passa de 64 KiB", STR_PRINT(group->name),
                 (unsigned long long)span);
        }
    }
    return true;
}

/* The frame of group `index` of module `m`. */
static bool module_group_frame(Linker *linker, int m, unsigned index, uint64_t *frame) {
    const DosOmfModule *module = &linker->modules[m];
    if (index == 0 || index >= module->groups.count) {
        return invalid_index(linker, module, "grupo", index);
    }
    const DosOmfGroup *definition = vec_at(&module->groups, index);
    *frame = group_named(linker, upper_name(linker->arena, definition->name))->frame;
    return true;
}

static LinkSymbol *symbol_named(const Linker *linker, Str name) {
    uintptr_t index = (uintptr_t)map_get(&linker->symbol_index, name);
    return index != 0 ? vec_at(&linker->symbols, index - 1) : nullptr;
}

static void add_symbol(Linker *linker, Str name, uint64_t linear, uint64_t frame) {
    *(LinkSymbol *)vec_push(&linker->symbols) = (LinkSymbol){ name, linear, frame };
    map_put(&linker->symbol_index, name, (void *)(uintptr_t)linker->symbols.count);
}

static int compare_names(const void *a, const void *b) {
    return compare_text(*(const Str *)a, *(const Str *)b);
}

/* Public symbols get an address; then every external must name one. */
static bool resolve_symbols(Linker *linker) {
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t i = 0; i < module->publics.count; i++) {
            const DosOmfPublic *definition = vec_at(&module->publics, i);
            if (definition->segment == 0) {
                warn(linker, "publico absoluto %.*s ignorado", STR_PRINT(definition->name));
                continue;
            }
            if (symbol_named(linker, definition->name) != nullptr) {
                error_set(linker->error, "simbolo publico %.*s definido em mais de um objeto",
                          STR_PRINT(definition->name));
                return false;
            }
            const Part *part;
            if (!segment_part(linker, m, definition->segment, &part)) {
                return false;
            }
            uint64_t frame = output_frame(linker, part->output);
            if (definition->group != 0
                && !module_group_frame(linker, m, definition->group, &frame)) {
                return false;
            }
            add_symbol(linker, definition->name, part_linear(linker, part) + definition->offset,
                       frame);
        }
    }
    LinkGroup *dgroup = group_named(linker, STR_LIT("DGROUP"));
    for (size_t i = 0; i < linker->commons.count; i++) {
        const CommonPlace *place = vec_at(&linker->commons, i);
        if (symbol_named(linker, place->name) == nullptr) {
            const DosOmfOutputSegment *segment = &output_at(linker, place->output)->segment;
            uint64_t frame = dgroup != nullptr ? dgroup->frame : segment->start >> 4;
            add_symbol(linker, place->name, segment->start + place->at, frame);
        }
    }
    Vec missing;
    vec_init(&missing, linker->arena, sizeof(Str));
    Map seen;
    map_init(&seen, linker->arena);
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t k = 1; k < module->externs.count; k++) {
            Str name = *(Str *)vec_at(&module->externs, k);
            if (name.length > 0 && symbol_named(linker, name) == nullptr
                && map_get(&seen, name) == nullptr) {
                map_put(&seen, name, &seen);
                *(Str *)vec_push(&missing) = name;
            }
        }
    }
    if (missing.count == 0) {
        return true;
    }
    qsort(missing.items, missing.count, sizeof(Str), compare_names);
    StrBuilder names;
    str_builder_init(&names, linker->arena);
    for (size_t i = 0; i < missing.count; i++) {
        if (i > 0) {
            str_builder_append(&names, STR_LIT(", "));
        }
        str_builder_append(&names, *(Str *)vec_at(&missing, i));
    }
    error_set(linker->error, "simbolo externo sem definicao: %.*s",
              STR_PRINT(str_builder_result(&names)));
    return false;
}

static bool outside_image(Linker *linker, const DosOmfModule *module, uint64_t at,
                          uint64_t size) {
    if (at + size <= linker->total) {
        return false;
    }
    error_set(linker->error, "%.*s: dados ou correcao fora dos segmentos (em %05llXh)",
              STR_PRINT(path_name(module->path)), (unsigned long long)at);
    return true;
}

static bool copy_data(Linker *linker) {
    linker->image = arena_alloc(linker->arena, linker->total + 1);
    memset(linker->image, 0, linker->total + 1);
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t i = 0; i < module->data.count; i++) {
            const DosOmfData *data = vec_at(&module->data, i);
            const Part *part;
            if (!segment_part(linker, m, data->segment, &part)) {
                return false;
            }
            uint64_t linear = part_linear(linker, part) + data->offset;
            if (data->bytes.length == 0) {
                continue;
            }
            if (outside_image(linker, module, linear, data->bytes.length)) {
                return false;
            }
            memcpy(linker->image + linear, data->bytes.data, data->bytes.length);
            if (linear + data->bytes.length > linker->filled) {
                linker->filled = linear + data->bytes.length;
            }
        }
    }
    return true;
}

/* The linear address and natural frame of a fixup's (or the entry point's) target. */
static bool find_target(Linker *linker, int m, DosOmfReference target, uint64_t *linear,
                        uint64_t *frame) {
    const DosOmfModule *module = &linker->modules[m];
    switch (target.method) {
    case 0: {                               /* a segment */
        const Part *part;
        if (!segment_part(linker, m, target.index, &part)) {
            return false;
        }
        *linear = part_linear(linker, part);
        *frame = output_frame(linker, part->output);
        return true;
    }
    case 1:                                 /* a group */
        if (!module_group_frame(linker, m, target.index, frame)) {
            return false;
        }
        *linear = *frame << 4;
        return true;
    case 2: {                               /* an external symbol */
        const LinkSymbol *symbol = nullptr;
        if (target.index < module->externs.count) {
            symbol = symbol_named(linker, *(Str *)vec_at(&module->externs, target.index));
        }
        if (symbol == nullptr) {
            return invalid_index(linker, module, "externo", target.index);
        }
        *linear = symbol->linear;
        *frame = symbol->frame;
        return true;
    }
    default:
        error_set(linker->error, "%.*s: metodo de alvo %d nao suportado",
                  STR_PRINT(module->path), target.method);
        return false;
    }
}

/* The frame a fixup is relative to. Method 4 is the data's own segment; 5 is the target's
   frame. */
static bool find_frame(Linker *linker, int m, DosOmfReference reference, uint16_t data_segment,
                       uint64_t target_frame, uint64_t *frame) {
    const DosOmfModule *module = &linker->modules[m];
    uint64_t linear;
    switch (reference.method) {
    case 0:
    case 2:
        return find_target(linker, m, reference, &linear, frame);
    case 1:
        return module_group_frame(linker, m, reference.index, frame);
    case 4: {
        const Part *part;
        if (!segment_part(linker, m, data_segment, &part)) {
            return false;
        }
        *frame = output_frame(linker, part->output);
        return true;
    }
    case 5:
        *frame = target_frame;
        return true;
    default:
        error_set(linker->error, "%.*s: metodo de quadro %d nao suportado",
                  STR_PRINT(module->path), reference.method);
        return false;
    }
}

static void add_to_word(uint8_t *at, int64_t value) {
    uint64_t word = (uint64_t)(at[0] | at[1] << 8) + (uint64_t)value;
    at[0] = (uint8_t)word;
    at[1] = (uint8_t)(word >> 8);
}

static void add_to_dword(uint8_t *at, int64_t value) {
    uint64_t dword = (uint64_t)at[0] | (uint64_t)at[1] << 8 | (uint64_t)at[2] << 16
                     | (uint64_t)at[3] << 24;
    dword += (uint64_t)value;
    for (int i = 0; i < 4; i++) {
        at[i] = (uint8_t)(dword >> (8 * i));
    }
}

static void add_relocation(Linker *linker, uint64_t frame, uint64_t at) {
    *(DosMzRelocation *)vec_push(&linker->relocations) = (DosMzRelocation){
        (uint32_t)frame, (uint32_t)(at - (frame << 4)) };
}

/* Bytes a location type patches. */
static uint64_t location_size(uint8_t location) {
    switch (location) {
    case 0:
    case 4:
        return 1;
    case 3:
    case 9:
    case 13:
        return 4;
    default:
        return 2;
    }
}

static bool apply_fixup(Linker *linker, int m, const DosOmfFixup *fixup) {
    const DosOmfModule *module = &linker->modules[m];
    const Part *part;
    if (!segment_part(linker, m, fixup->segment, &part)) {
        return false;
    }
    uint64_t at = part_linear(linker, part) + fixup->data_offset + fixup->location_offset;
    uint64_t target;
    uint64_t target_frame;
    uint64_t frame;
    if (!find_target(linker, m, fixup->target, &target, &target_frame)
        || !find_frame(linker, m, fixup->frame, fixup->segment, target_frame, &frame)) {
        return false;
    }
    int64_t target_linear = (int64_t)target + fixup->displacement;
    uint64_t here_frame = output_frame(linker, part->output);
    uint8_t location = fixup->location;
    bool known = location <= 5 || location == 9 || location == 13;
    if (known && outside_image(linker, module, at, location_size(location))) {
        return false;
    }
    uint8_t *patch = linker->image + at;
    switch (location) {
    case 0:
    case 1:
    case 4:
    case 5:
    case 9:
    case 13: {
        int64_t value = fixup->segment_relative
                            ? target_linear - (int64_t)(frame << 4)
                            : target_linear - (int64_t)(at + location_size(location));
        if (location == 1 || location == 5) {
            if (fixup->segment_relative && (value < 0 || value > 0xFFFF)) {
                warn(linker, "%.*s: offset fora do quadro em %05llXh",
                     STR_PRINT(path_name(module->path)), (unsigned long long)at);
            }
            add_to_word(patch, value);
        } else if (location == 0) {
            patch[0] = (uint8_t)(patch[0] + value);
        } else if (location == 4) {
            patch[0] = (uint8_t)(patch[0] + high_byte_of(value));
        } else {
            add_to_dword(patch, value);
        }
        break;
    }
    case 2:                                 /* a segment base: the loader adds the load segment */
        add_to_word(patch, (int64_t)frame);
        add_relocation(linker, here_frame, at);
        break;
    case 3:                                 /* offset, then segment base */
        add_to_word(patch, target_linear - (int64_t)(frame << 4));
        add_to_word(patch + 2, (int64_t)frame);
        add_relocation(linker, here_frame, at + 2);
        break;
    default:
        error_set(linker->error, "%.*s: tipo de correcao %d nao suportado",
                  STR_PRINT(path_name(module->path)), location);
        return false;
    }
    if (at + 4 > linker->filled) {
        linker->filled = at + 4;
    }
    return true;
}

static bool apply_fixups(Linker *linker) {
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t i = 0; i < module->fixups.count; i++) {
            if (!apply_fixup(linker, m, vec_at(&module->fixups, i))) {
                return false;
            }
        }
    }
    return true;
}

static bool find_entry(Linker *linker, DosOmfLink *link) {
    bool found = false;
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        if (!module->has_start) {
            continue;
        }
        if (found) {
            error_set(linker->error, "mais de um ponto de entrada (..start) entre os objetos");
            return false;
        }
        uint64_t target;
        uint64_t target_frame;
        if (!find_target(linker, m, module->start_target, &target, &target_frame)) {
            return false;
        }
        uint64_t frame = target_frame;     /* method 4 (the data's segment) means the target's */
        if (module->start_frame.method != 4
            && !find_frame(linker, m, module->start_frame, 0, target_frame, &frame)) {
            return false;
        }
        link->entry_cs = frame;
        link->entry_ip = (int64_t)target + module->start_displacement - (int64_t)(frame << 4);
        found = true;
    }
    if (!found) {
        error_set(linker->error,
                  "sem ponto de entrada: marque o inicio do programa com o label ..start");
        return false;
    }
    return true;
}

static void find_stack(Linker *linker, DosOmfLink *link) {
    for (size_t i = 0; i < linker->outputs.count; i++) {
        const DosOmfOutputSegment *segment = &output_at(linker, (int)i)->segment;
        if (segment->combine == 5) {
            link->stack_ss = segment->start >> 4;
            link->stack_sp = (int64_t)(segment->start + segment->size - (link->stack_ss << 4));
            if (link->stack_sp > 0xFFFF) {
                link->stack_sp = 0xFFFE;
            }
            return;
        }
    }
    warn(linker, "sem segmento de pilha (segment stack stack): o DOS usa SS = inicio do "
                 "programa e SP = 0");
    link->stack_ss = 0;
    link->stack_sp = 0;
}

static void fill_result(Linker *linker, const int *order, DosOmfLink *link) {
    Arena *arena = linker->arena;
    vec_init(&link->segments, arena, sizeof(DosOmfOutputSegment));
    for (size_t i = 0; i < linker->outputs.count; i++) {
        *(DosOmfOutputSegment *)vec_push(&link->segments) = output_at(linker, order[i])->segment;
    }
    /* An object with two SEGDEFs of the same name keeps one entry, at the last address. */
    vec_init(&link->contributions, arena, sizeof(DosOmfContribution));
    for (int m = 0; m < linker->module_count; m++) {
        const DosOmfModule *module = &linker->modules[m];
        for (size_t s = 1; s < module->segments.count; s++) {
            Str name = ((DosOmfSegment *)vec_at(&module->segments, s))->name;
            uint64_t linear = part_linear(linker, &linker->parts[m][s]);
            DosOmfContribution *entry = nullptr;
            for (size_t i = 0; i < link->contributions.count && entry == nullptr; i++) {
                DosOmfContribution *existing = vec_at(&link->contributions, i);
                if (existing->module == m && str_equal(existing->segment, name)) {
                    entry = existing;
                }
            }
            if (entry == nullptr) {
                entry = vec_push(&link->contributions);
            }
            *entry = (DosOmfContribution){ m, name, linear };
        }
    }
    vec_init(&link->publics, arena, sizeof(DosOmfSymbol));
    for (size_t i = 0; i < linker->symbols.count; i++) {
        const LinkSymbol *symbol = vec_at(&linker->symbols, i);
        *(DosOmfSymbol *)vec_push(&link->publics) = (DosOmfSymbol){
            symbol->name, symbol->frame, (int64_t)symbol->linear - (int64_t)(symbol->frame << 4) };
    }
    vec_init(&link->groups, arena, sizeof(DosOmfGroupFrame));
    for (size_t i = 0; i < linker->groups.count; i++) {
        const LinkGroup *group = vec_at(&linker->groups, i);
        *(DosOmfGroupFrame *)vec_push(&link->groups) = (DosOmfGroupFrame){ group->name,
                                                                           group->frame };
    }
    link->relocations = linker->relocations;
    link->warnings = linker->warnings;
    uint64_t filled = linker->filled > 1 ? linker->filled : 1;
    link->image_size = filled < linker->total ? filled : linker->total;
    link->exe = dos_mz_build(arena, linker->image, link->image_size, linker->relocations.items,
                             linker->relocations.count, linker->total - link->image_size,
                             (uint32_t)link->entry_cs, (uint32_t)link->entry_ip,
                             (uint32_t)link->stack_ss, (uint32_t)link->stack_sp);
}

bool dos_omf_link(Arena *arena, const DosOmfModule *modules, int module_count,
                  DosOmfLink *link, Error *error) {
    *link = (DosOmfLink){ 0 };
    Linker linker = {
        .arena = arena,
        .modules = modules,
        .module_count = module_count,
        .parts = arena_alloc(arena, ((size_t)module_count + 1) * sizeof(Part *)),
        .error = error,
    };
    vec_init(&linker.outputs, arena, sizeof(OutputSegment));
    vec_init(&linker.groups, arena, sizeof(LinkGroup));
    vec_init(&linker.symbols, arena, sizeof(LinkSymbol));
    vec_init(&linker.commons, arena, sizeof(CommonPlace));
    vec_init(&linker.relocations, arena, sizeof(DosMzRelocation));
    vec_init(&linker.warnings, arena, sizeof(Str));
    map_init(&linker.group_index, arena);
    map_init(&linker.symbol_index, arena);
    map_init(&linker.common_index, arena);

    collect_segments(&linker);
    place_contributions(&linker);
    int *order = image_order(&linker);
    place_segments(&linker, order);
    if (!collect_groups(&linker) || !resolve_symbols(&linker) || !copy_data(&linker)
        || !apply_fixups(&linker) || !find_entry(&linker, link)) {
        return false;
    }
    find_stack(&linker, link);
    fill_result(&linker, order, link);
    return true;
}

/* ------------------------------------------------------------------ the map */

typedef struct {
    Str name;
    uint64_t frame;
    int64_t offset;
    int64_t address;
} MapSymbol;

static int compare_map_symbols(const void *a, const void *b) {
    const MapSymbol *left = a;
    const MapSymbol *right = b;
    if (left->address != right->address) {
        return left->address < right->address ? -1 : 1;
    }
    return compare_text(left->name, right->name);
}

static void map_groups(StrBuilder *out, const DosOmfLink *link) {
    size_t count = link->groups.count;
    if (count == 0) {
        return;
    }
    /* By frame, with an insertion sort so groups with the same frame keep their order. */
    DosOmfGroupFrame *groups = arena_alloc(out->arena, count * sizeof *groups);
    for (size_t i = 0; i < count; i++) {
        DosOmfGroupFrame group = *(DosOmfGroupFrame *)vec_at(&link->groups, i);
        size_t j = i;
        while (j > 0 && groups[j - 1].frame > group.frame) {
            groups[j] = groups[j - 1];
            j -= 1;
        }
        groups[j] = group;
    }
    str_builder_append(out, STR_LIT("\n Origin   Group\n"));
    for (size_t i = 0; i < count; i++) {
        str_builder_append_char(out, ' ');
        append_hex(out, (int64_t)groups[i].frame, 4);
        str_builder_append_format(out, ":0  %.*s\n", STR_PRINT(groups[i].name));
    }
}

Str dos_omf_map_text(Arena *arena, const DosOmfLink *link) {
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append(&out, STR_LIT(" Start  Stop   Length Name               Class\n\n"));
    for (size_t i = 0; i < link->segments.count; i++) {
        const DosOmfOutputSegment *segment = vec_at(&link->segments, i);
        uint64_t stop = segment->size > 0 ? segment->start + segment->size - 1 : segment->start;
        str_builder_append_char(&out, ' ');
        append_hex(&out, (int64_t)segment->start, 5);
        str_builder_append(&out, STR_LIT("H "));
        append_hex(&out, (int64_t)stop, 5);
        str_builder_append(&out, STR_LIT("H "));
        append_hex(&out, (int64_t)segment->size, 5);
        str_builder_append(&out, STR_LIT("H "));
        append_padded(&out, segment->name, 18);
        str_builder_append_format(&out, " %.*s\n", STR_PRINT(segment->class_name));
    }
    map_groups(&out, link);
    str_builder_append(&out, STR_LIT("\n  Address         Publics by Value\n\n"));
    size_t count = link->publics.count;
    MapSymbol *symbols = arena_alloc(arena, (count + 1) * sizeof *symbols);
    for (size_t i = 0; i < count; i++) {
        const DosOmfSymbol *symbol = vec_at(&link->publics, i);
        symbols[i] = (MapSymbol){ symbol->name, symbol->frame, symbol->offset,
                                  (int64_t)(symbol->frame * 16) + symbol->offset };
    }
    qsort(symbols, count, sizeof *symbols, compare_map_symbols);
    for (size_t i = 0; i < count; i++) {
        str_builder_append(&out, STR_LIT("  "));
        append_hex(&out, (int64_t)symbols[i].frame, 4);
        str_builder_append_char(&out, ':');
        append_hex(&out, symbols[i].offset, 4);
        str_builder_append_format(&out, "       %.*s\n", STR_PRINT(symbols[i].name));
    }
    str_builder_append(&out, STR_LIT("\nProgram entry point at "));
    append_hex(&out, (int64_t)link->entry_cs, 4);
    str_builder_append_char(&out, ':');
    append_hex(&out, link->entry_ip, 4);
    str_builder_append(&out, STR_LIT("\nStack at "));
    append_hex(&out, (int64_t)link->stack_ss, 4);
    str_builder_append_char(&out, ':');
    append_hex(&out, link->stack_sp, 4);
    str_builder_append_char(&out, '\n');
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ files */

bool dos_omf_link_files(Arena *arena, const Str *objects, int object_count, Str output,
                        Str map_path, DosOmfLink *link, Error *error) {
    DosOmfModule *modules = arena_alloc(arena, ((size_t)object_count + 1) * sizeof *modules);
    for (int i = 0; i < object_count; i++) {
        Str data;
        if (!file_read_all(arena, objects[i], &data, error)
            || !dos_omf_read(arena, (const uint8_t *)data.data, data.length, objects[i],
                             &modules[i], error)) {
            return false;
        }
    }
    if (!dos_omf_link(arena, modules, object_count, link, error)
        || !file_write_all(output, link->exe, error)) {
        return false;
    }
    if (map_path.length > 0 && !file_write_all(map_path, dos_omf_map_text(arena, link), error)) {
        return false;
    }
    return true;
}
