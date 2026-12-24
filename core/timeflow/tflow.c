/*
 * timeflow/tflow.c — the info of a recording and the .tflow file. See timeflow/tflow.h.
 *
 * The file is written and read as a stream: the journal can be as large as the ring (up to
 * 1 GB), so it goes from the recording to the file and back in pieces, never through a
 * second copy in memory. The small chunks are built in memory first, since their size goes
 * before them.
 */
#include "timeflow/tflow.h"

#include <string.h>

#include "base/file.h"

static const uint8_t MAGIC[8] = { 'T', 'F', 'L', 'O', 'W', '\r', '\n', 0x1A };

/* Fixed part of the RECD payload, before the base and the journal. */
constexpr size_t RECD_HEADER = 8 * 8 + 1 + (8 + 4 + 4 + 8 + 8) + 8;
/* Limits that keep a damaged file from asking for absurd amounts of memory. */
constexpr uint64_t MAX_MEMORY = 256u << 20;
constexpr size_t STREAM_PIECE = 1u << 20;

/* ------------------------------------------------------------------ the info */

void tf_info_init(TfInfo *info, Arena *arena) {
    memset(info, 0, sizeof *info);
    info->arena = arena;
    vec_init(&info->sources, arena, sizeof(TfSource));
    vec_init(&info->lines, arena, sizeof(TfLine));
    vec_init(&info->symbols, arena, sizeof(TfSymbol));
    vec_init(&info->facts, arena, sizeof(TfFact));
    vec_init(&info->marks, arena, sizeof(TfMark));
    vec_init(&info->jumps, arena, sizeof(uint64_t));
    vec_init(&info->outside, arena, sizeof(TfOutside));
    vec_init(&info->hidden, arena, sizeof(TfHiddenWriter));
    map_init(&info->symbol_index, arena);
}

void tf_info_add_outside(TfInfo *info, const TfOutside *outside) {
    *(TfOutside *)vec_push(&info->outside) = *outside;
}

void tf_info_add_hidden(TfInfo *info, uint64_t address, TfHiddenKind kind, Str callee,
                        Str library) {
    *(TfHiddenWriter *)vec_push(&info->hidden) = (TfHiddenWriter){
        address, kind, str_copy(info->arena, callee), str_copy(info->arena, library) };
}

uint32_t tf_info_add_source(TfInfo *info, Str path, Str text) {
    for (size_t i = 0; i < info->sources.count; i++) {
        if (str_equal(((TfSource *)vec_at(&info->sources, i))->path, path)) {
            return (uint32_t)i;
        }
    }
    TfSource *source = vec_push(&info->sources);
    source->path = str_copy(info->arena, path);
    source->text = str_copy(info->arena, text);
    return (uint32_t)(info->sources.count - 1);
}

void tf_info_add_line(TfInfo *info, uint64_t address, uint32_t size, uint32_t source,
                      int32_t line, Str text) {
    TfLine *entry = vec_push(&info->lines);
    *entry = (TfLine){ .address = address, .size = size, .source = source, .line = line,
                       .text = str_copy(info->arena, text) };
}

void tf_info_add_symbol(TfInfo *info, Str name, uint64_t address, uint64_t size) {
    uintptr_t found = (uintptr_t)map_get(&info->symbol_index, name);
    if (found != 0) {
        TfSymbol *symbol = vec_at(&info->symbols, found - 1);
        symbol->address = address;
        symbol->size = size;
        return;
    }
    TfSymbol *symbol = vec_push(&info->symbols);
    *symbol = (TfSymbol){ .name = str_copy(info->arena, name), .address = address,
                          .size = size };
    map_put(&info->symbol_index, symbol->name, (void *)(uintptr_t)info->symbols.count);
}

void tf_info_add_fact(TfInfo *info, uint64_t address, Str symbol, uint8_t flags) {
    TfFact *fact = vec_push(&info->facts);
    *fact = (TfFact){ .address = address, .symbol = str_copy(info->arena, symbol),
                      .flags = flags };
}

void tf_info_set_mark(TfInfo *info, uint64_t tick, Str label) {
    size_t at = 0;
    while (at < info->marks.count && ((TfMark *)vec_at(&info->marks, at))->tick < tick) {
        at += 1;
    }
    if (at == info->marks.count || ((TfMark *)vec_at(&info->marks, at))->tick != tick) {
        (void)vec_push(&info->marks);
        TfMark *marks = info->marks.items;
        memmove(marks + at + 1, marks + at, (info->marks.count - 1 - at) * sizeof *marks);
    }
    TfMark *mark = vec_at(&info->marks, at);
    *mark = (TfMark){ .tick = tick, .label = str_copy(info->arena, label) };
}

void tf_info_set_view(TfInfo *info, Str text) {
    info->view = text.length > 0 ? str_copy(info->arena, text) : (Str){ 0 };
}

bool tf_info_remove_mark(TfInfo *info, uint64_t tick) {
    TfMark *marks = info->marks.items;
    for (size_t i = 0; i < info->marks.count; i++) {
        if (marks[i].tick == tick) {
            memmove(marks + i, marks + i + 1, (info->marks.count - 1 - i) * sizeof *marks);
            info->marks.count -= 1;
            return true;
        }
    }
    return false;
}

void tf_info_add_jump(TfInfo *info, uint64_t address) {
    *(uint64_t *)vec_push(&info->jumps) = address;
}

bool tf_info_is_jump(const TfInfo *info, uint64_t address) {
    const uint64_t *jumps = info->jumps.items;
    size_t low = 0;
    size_t high = info->jumps.count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (jumps[middle] < address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low < info->jumps.count && jumps[low] == address;
}

/* Insertion sort by the leading uint64_t address: stable, and nearly linear on the
   mostly sorted lists the callers give. */
static void sort_by_address(Vec *items) {
    size_t size = items->item_size;
    uint8_t *base = items->items;
    uint8_t *held = arena_alloc(items->arena, size);
    for (size_t i = 1; i < items->count; i++) {
        uint64_t address;
        memcpy(&address, base + i * size, 8);
        size_t j = i;
        while (j > 0) {
            uint64_t before;
            memcpy(&before, base + (j - 1) * size, 8);
            if (before <= address) {
                break;
            }
            j -= 1;
        }
        if (j < i) {
            memcpy(held, base + i * size, size);
            memmove(base + (j + 1) * size, base + j * size, (i - j) * size);
            memcpy(base + j * size, held, size);
        }
    }
}

static_assert(offsetof(TfLine, address) == 0 && offsetof(TfFact, address) == 0);

void tf_info_finish(TfInfo *info) {
    sort_by_address(&info->lines);
    sort_by_address(&info->facts);
    sort_by_address(&info->jumps);
    sort_by_address(&info->hidden);
}

const TfLine *tf_info_line_at(const TfInfo *info, uint64_t address) {
    const TfLine *lines = info->lines.items;
    size_t low = 0;
    size_t high = info->lines.count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (lines[middle].address <= address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low == 0) {
        return nullptr;
    }
    const TfLine *line = &lines[low - 1];
    return address < line->address + line->size ? line : nullptr;
}

Vec tf_info_addresses_for(const TfInfo *info, Arena *arena, Str file, int line) {
    Vec addresses;
    vec_init(&addresses, arena, sizeof(uint64_t));
    for (size_t i = 0; i < info->lines.count; i++) {
        const TfLine *entry = vec_at(&info->lines, i);
        const TfSource *source = vec_at(&info->sources, entry->source);
        if (entry->line != line || !file_same_path(source->path, file)) {
            continue;
        }
        /* The lines are sorted: only a repeat of the last address can come. */
        if (addresses.count > 0
            && *(uint64_t *)vec_at(&addresses, addresses.count - 1) == entry->address) {
            continue;
        }
        *(uint64_t *)vec_push(&addresses) = entry->address;
    }
    return addresses;
}

const TfSymbol *tf_info_symbol(const TfInfo *info, Str name) {
    uintptr_t found = (uintptr_t)map_get(&info->symbol_index, name);
    return found != 0 ? vec_at(&info->symbols, found - 1) : nullptr;
}

const TfSource *tf_info_source(const TfInfo *info, Str path) {
    for (size_t i = 0; i < info->sources.count; i++) {
        const TfSource *source = vec_at(&info->sources, i);
        if (file_same_path(source->path, path)) {
            return source;
        }
    }
    return nullptr;
}

/* ------------------------------------------------------------------ writing */

static void pack(StrBuilder *out, uint64_t value, int size) {
    for (int i = 0; i < size; i++) {
        str_builder_append_char(out, (char)(uint8_t)(value >> (8 * i)));
    }
}

static void pack_str(StrBuilder *out, Str text) {
    pack(out, text.length, 4);
    str_builder_append(out, text);
}

typedef struct {
    FileHandle file;
    bool is_ok;
} Writer;

static void put(Writer *writer, const void *bytes, size_t size) {
    if (writer->is_ok && size > 0) {
        writer->is_ok = file_write(writer->file, bytes, size);
    }
}

static void put_chunk_header(Writer *writer, const char *tag, uint64_t size) {
    uint8_t header[12];
    memcpy(header, tag, 4);
    for (int i = 0; i < 8; i++) {
        header[4 + i] = (uint8_t)(size >> (8 * i));
    }
    put(writer, header, sizeof header);
}

static void put_chunk(Writer *writer, const char *tag, const StrBuilder *payload) {
    Str bytes = str_builder_result(payload);
    put_chunk_header(writer, tag, bytes.length);
    put(writer, bytes.data, bytes.length);
}

static void put_info(Writer *writer, Arena *arena, const TfInfo *info) {
    StrBuilder out;
    str_builder_init(&out, arena);
    pack_str(&out, info->machine);
    pack_str(&out, info->program);
    pack_str(&out, info->root);
    pack(&out, info->ring, 8);
    put_chunk(writer, "INFO", &out);

    str_builder_init(&out, arena);
    pack(&out, info->sources.count, 4);
    for (size_t i = 0; i < info->sources.count; i++) {
        const TfSource *source = vec_at(&info->sources, i);
        pack_str(&out, source->path);
        pack_str(&out, source->text);
    }
    put_chunk(writer, "SRCS", &out);

    str_builder_init(&out, arena);
    pack(&out, info->lines.count, 4);
    for (size_t i = 0; i < info->lines.count; i++) {
        const TfLine *line = vec_at(&info->lines, i);
        pack(&out, line->address, 8);
        pack(&out, line->size, 4);
        pack(&out, line->source, 4);
        pack(&out, (uint32_t)line->line, 4);
        pack_str(&out, line->text);
    }
    put_chunk(writer, "LINE", &out);

    str_builder_init(&out, arena);
    pack(&out, info->symbols.count, 4);
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        pack_str(&out, symbol->name);
        pack(&out, symbol->address, 8);
        pack(&out, symbol->size, 8);
    }
    put_chunk(writer, "SYMB", &out);

    str_builder_init(&out, arena);
    pack(&out, info->facts.count, 4);
    for (size_t i = 0; i < info->facts.count; i++) {
        const TfFact *fact = vec_at(&info->facts, i);
        pack(&out, fact->address, 8);
        pack_str(&out, fact->symbol);
        pack(&out, fact->flags, 1);
    }
    put_chunk(writer, "FACT", &out);

    str_builder_init(&out, arena);
    pack(&out, info->marks.count, 4);
    for (size_t i = 0; i < info->marks.count; i++) {
        const TfMark *mark = vec_at(&info->marks, i);
        pack(&out, mark->tick, 8);
        pack_str(&out, mark->label);
    }
    put_chunk(writer, "MARK", &out);

    if (info->view.length > 0) {
        str_builder_init(&out, arena);
        pack_str(&out, info->view);
        put_chunk(writer, "VIEW", &out);
    }

    if (info->frame_address == 0 && info->jumps.count == 0) {
        return;                 /* DOS: the files stay as phase FX2 wrote them */
    }
    str_builder_init(&out, arena);
    pack(&out, info->frame_address, 8);
    pack(&out, info->first_frame, 8);
    if (info->capture_address != 0) {   /* older readers stop after the first two */
        pack(&out, info->capture_address, 8);
        pack(&out, info->capture_first_frame, 8);
    }
    put_chunk(writer, "FRAM", &out);
    str_builder_init(&out, arena);
    pack(&out, info->jumps.count, 4);
    for (size_t i = 0; i < info->jumps.count; i++) {
        pack(&out, *(uint64_t *)vec_at(&info->jumps, i), 8);
    }
    put_chunk(writer, "JUMP", &out);
    str_builder_init(&out, arena);
    pack(&out, info->outside.count, 4);
    for (size_t i = 0; i < info->outside.count; i++) {
        const TfOutside *outside = vec_at(&info->outside, i);
        pack(&out, outside->tick, 8);
        pack(&out, outside->address, 8);
        pack(&out, outside->size, 4);
        pack(&out, outside->since, 8);
        pack(&out, outside->since_start ? 1 : 0, 1);
    }
    put_chunk(writer, "OUTS", &out);
    str_builder_init(&out, arena);
    pack(&out, info->hidden.count, 4);
    for (size_t i = 0; i < info->hidden.count; i++) {
        const TfHiddenWriter *hidden = vec_at(&info->hidden, i);
        pack(&out, hidden->address, 8);
        pack(&out, hidden->kind, 1);
        pack_str(&out, hidden->callee);
        pack_str(&out, hidden->library);
    }
    put_chunk(writer, "HIDW", &out);
}

constexpr size_t CAPTURE_HEADER = 8 + 4 + 4 + 4 + 4;

static void put_screens(Writer *writer, const TfScreens *screens) {
    size_t count = tf_screens_count(screens);
    uint64_t size = 4;
    for (size_t i = 0; i < count; i++) {
        size += CAPTURE_HEADER + tf_screens_at(screens, i)->data.length;
    }
    put_chunk_header(writer, "SCRN", size);
    uint8_t head[CAPTURE_HEADER];
    for (int b = 0; b < 4; b++) {
        head[b] = (uint8_t)(count >> (8 * b));
    }
    put(writer, head, 4);
    for (size_t i = 0; i < count; i++) {
        const TfCapture *capture = tf_screens_at(screens, i);
        uint64_t fields[] = { capture->frame, capture->milliseconds, capture->width,
                              capture->height, capture->data.length };
        int sizes[] = { 8, 4, 4, 4, 4 };
        size_t at = 0;
        for (size_t f = 0; f < 5; f++) {
            for (int b = 0; b < sizes[f]; b++) {
                head[at++] = (uint8_t)(fields[f] >> (8 * b));
            }
        }
        put(writer, head, sizeof head);
        put(writer, capture->data.data, capture->data.length);
    }
}

static void put_recording(Writer *writer, Arena *arena, const TfRecording *recording) {
    size_t used = tf_recording_used(recording);
    StrBuilder out;
    str_builder_init(&out, arena);
    pack(&out, recording->memory_start, 8);
    pack(&out, recording->memory_size, 8);
    pack(&out, recording->base_tick, 8);
    pack(&out, recording->now_tick, 8);
    pack(&out, recording->run_count, 8);
    pack(&out, recording->write_count, 8);
    pack(&out, recording->dropped_runs, 8);
    pack(&out, recording->dropped_writes, 8);
    pack(&out, recording->has_open, 1);
    pack(&out, recording->open.tick, 8);
    pack(&out, recording->open.count, 4);
    pack(&out, recording->open.segment, 4);
    pack(&out, recording->open.start, 8);
    pack(&out, recording->open.last, 8);
    pack(&out, used, 8);
    put_chunk_header(writer, "RECD", RECD_HEADER + recording->memory_size + used);
    Str header = str_builder_result(&out);
    put(writer, header.data, header.length);
    put(writer, recording->base, recording->memory_size);

    uint8_t *piece = arena_alloc(arena, STREAM_PIECE);
    for (size_t done = 0; done < used && writer->is_ok;) {
        size_t size = used - done < STREAM_PIECE ? used - done : STREAM_PIECE;
        tf_recording_read(recording, recording->first + done, piece, size);
        put(writer, piece, size);
        done += size;
    }
}

bool tf_file_save(Str path, const TfInfo *info, const TfRecording *recording, Error *error) {
    return tf_file_save_with(path, info, recording, nullptr, error);
}

bool tf_file_save_with(Str path, const TfInfo *info, const TfRecording *recording,
                       const TfScreens *screens, Error *error) {
    FileProblem problem;
    Writer writer = { .is_ok = true };
    if (!file_open(path, FILE_OPEN_CREATE, &writer.file, &problem)) {
        error_set(error, "nao foi possivel criar %.*s", STR_PRINT(path));
        return false;
    }
    Arena arena;
    arena_init(&arena, 64 * 1024);
    uint8_t version[4];
    for (int i = 0; i < 4; i++) {
        version[i] = (uint8_t)(TF_FILE_VERSION >> (8 * i));
    }
    put(&writer, MAGIC, sizeof MAGIC);
    put(&writer, version, sizeof version);
    put_info(&writer, &arena, info);
    put_recording(&writer, &arena, recording);
    if (screens != nullptr && tf_screens_count(screens) > 0) {
        put_screens(&writer, screens);
    }
    put_chunk_header(&writer, "END ", 0);
    arena_free(&arena);
    file_close(writer.file);
    if (!writer.is_ok) {
        error_set(error, "erro ao gravar %.*s", STR_PRINT(path));
    }
    return writer.is_ok;
}

/* ------------------------------------------------------------------ reading */

typedef struct {
    FileHandle file;
    uint64_t position;
    uint64_t size;              /* of the file */
} Reader;

static bool get(Reader *reader, void *buffer, size_t size) {
    uint8_t *out = buffer;
    while (size > 0) {
        size_t piece = size < STREAM_PIECE ? size : STREAM_PIECE;
        size_t got;
        if (!file_read(reader->file, out, piece, &got) || got == 0) {
            return false;
        }
        reader->position += got;
        out += got;
        size -= got;
    }
    return true;
}

/* A chunk payload in memory, read field by field; any read past its end fails the rest. */
typedef struct {
    const uint8_t *data;
    size_t size;
    size_t at;
    bool is_ok;
} Cursor;

static uint64_t take(Cursor *cursor, int size) {
    if (!cursor->is_ok || cursor->size - cursor->at < (size_t)size) {
        cursor->is_ok = false;
        return 0;
    }
    uint64_t value = 0;
    for (int i = size - 1; i >= 0; i--) {
        value = value << 8 | cursor->data[cursor->at + (size_t)i];
    }
    cursor->at += (size_t)size;
    return value;
}

static Str take_str(Cursor *cursor) {
    uint64_t length = take(cursor, 4);
    if (!cursor->is_ok || cursor->size - cursor->at < length) {
        cursor->is_ok = false;
        return (Str){ "", 0 };
    }
    Str text = { (const char *)cursor->data + cursor->at, (size_t)length };
    cursor->at += (size_t)length;
    return text;
}

/* The count of a list whose items take at least `item_size` bytes each. */
static uint64_t take_count(Cursor *cursor, size_t item_size) {
    uint64_t count = take(cursor, 4);
    if (count > (cursor->size - cursor->at) / item_size) {
        cursor->is_ok = false;
        return 0;
    }
    return count;
}

static void read_info(Cursor *cursor, TfInfo *info) {
    info->machine = str_copy(info->arena, take_str(cursor));
    info->program = str_copy(info->arena, take_str(cursor));
    info->root = str_copy(info->arena, take_str(cursor));
    info->ring = take(cursor, 8);
}

static void read_sources(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 8);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        Str path = take_str(cursor);
        Str text = take_str(cursor);
        TfSource *source = vec_push(&info->sources);
        source->path = str_copy(info->arena, path);
        source->text = str_copy(info->arena, text);
    }
}

static void read_lines(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 24);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        uint64_t address = take(cursor, 8);
        uint32_t size = (uint32_t)take(cursor, 4);
        uint32_t source = (uint32_t)take(cursor, 4);
        int32_t line = (int32_t)(uint32_t)take(cursor, 4);
        Str text = take_str(cursor);
        if (source >= info->sources.count) {
            cursor->is_ok = false;
            return;
        }
        tf_info_add_line(info, address, size, source, line, text);
    }
}

static void read_symbols(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 20);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        Str name = take_str(cursor);
        uint64_t address = take(cursor, 8);
        uint64_t size = take(cursor, 8);
        if (cursor->is_ok) {
            tf_info_add_symbol(info, name, address, size);
        }
    }
}

static void read_facts(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 13);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        uint64_t address = take(cursor, 8);
        Str symbol = take_str(cursor);
        uint8_t flags = (uint8_t)take(cursor, 1);
        if (cursor->is_ok) {
            tf_info_add_fact(info, address, symbol, flags);
        }
    }
}

static void read_marks(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 12);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        uint64_t tick = take(cursor, 8);
        Str label = take_str(cursor);
        if (cursor->is_ok) {
            tf_info_set_mark(info, tick, label);
        }
    }
}

static void read_frame(Cursor *cursor, TfInfo *info) {
    info->frame_address = take(cursor, 8);
    info->first_frame = take(cursor, 8);
    if (cursor->is_ok && cursor->size - cursor->at >= 16) {
        info->capture_address = take(cursor, 8);
        info->capture_first_frame = take(cursor, 8);
    }
}

static void read_outside(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 29);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        TfOutside outside = { .tick = take(cursor, 8), .address = take(cursor, 8) };
        outside.size = (uint32_t)take(cursor, 4);
        outside.since = take(cursor, 8);
        outside.since_start = take(cursor, 1) != 0;
        if (cursor->is_ok) {
            tf_info_add_outside(info, &outside);
        }
    }
}

static void read_hidden(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 17);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        uint64_t address = take(cursor, 8);
        TfHiddenKind kind = (TfHiddenKind)take(cursor, 1);
        Str callee = take_str(cursor);
        Str library = take_str(cursor);
        if (cursor->is_ok) {
            tf_info_add_hidden(info, address, kind, callee, library);
        }
    }
}

static void read_jumps(Cursor *cursor, TfInfo *info) {
    uint64_t count = take_count(cursor, 8);
    for (uint64_t i = 0; i < count && cursor->is_ok; i++) {
        tf_info_add_jump(info, take(cursor, 8));
    }
}

/* Images larger than this (compressed) mean a damaged file. */
constexpr uint64_t MAX_CAPTURE = 256u << 20;

/* The SCRN chunk, one capture at a time into `screens`. */
static bool read_screens(Reader *reader, uint64_t chunk_size, TfScreens *screens) {
    uint8_t head[CAPTURE_HEADER];
    if (chunk_size < 4 || !get(reader, head, 4)) {
        return false;
    }
    uint64_t left = chunk_size - 4;
    uint64_t count = (uint64_t)head[0] | (uint64_t)head[1] << 8 | (uint64_t)head[2] << 16
                     | (uint64_t)head[3] << 24;
    Arena scratch;
    arena_init(&scratch, 64 * 1024);
    bool is_ok = true;
    for (uint64_t i = 0; i < count && is_ok; i++) {
        if (left < CAPTURE_HEADER || !get(reader, head, sizeof head)) {
            is_ok = false;
            break;
        }
        left -= CAPTURE_HEADER;
        Cursor cursor = { head, sizeof head, 0, true };
        uint64_t frame = take(&cursor, 8);
        uint32_t milliseconds = (uint32_t)take(&cursor, 4);
        uint32_t width = (uint32_t)take(&cursor, 4);
        uint32_t height = (uint32_t)take(&cursor, 4);
        uint64_t size = take(&cursor, 4);
        if (size > left || size > MAX_CAPTURE) {
            is_ok = false;
            break;
        }
        char *bytes = arena_alloc(&scratch, (size_t)size + 1);
        is_ok = get(reader, bytes, (size_t)size)
                && tf_screens_add(screens, frame, milliseconds, width, height,
                                  (Str){ bytes, (size_t)size });
        left -= size;
        arena_free(&scratch);
        arena_init(&scratch, 64 * 1024);
    }
    arena_free(&scratch);
    return is_ok && left == 0;
}

/* The RECD chunk: its fixed part, then the base and the journal straight into the
   recording. */
static bool read_recording(Reader *reader, uint64_t chunk_size, TfRecording *recording) {
    uint8_t header[RECD_HEADER];
    if (chunk_size < RECD_HEADER || !get(reader, header, sizeof header)) {
        return false;
    }
    Cursor cursor = { header, sizeof header, 0, true };
    uint64_t memory_start = take(&cursor, 8);
    uint64_t memory_size = take(&cursor, 8);
    uint64_t base_tick = take(&cursor, 8);
    uint64_t now_tick = take(&cursor, 8);
    uint64_t run_count = take(&cursor, 8);
    uint64_t write_count = take(&cursor, 8);
    uint64_t dropped_runs = take(&cursor, 8);
    uint64_t dropped_writes = take(&cursor, 8);
    bool has_open = take(&cursor, 1) != 0;
    TfRun open = { .tick = take(&cursor, 8) };
    open.count = (uint32_t)take(&cursor, 4);
    open.segment = (uint32_t)take(&cursor, 4);
    open.start = take(&cursor, 8);
    open.last = take(&cursor, 8);
    uint64_t used = take(&cursor, 8);
    if (memory_size > MAX_MEMORY || used > reader->size
        || chunk_size != RECD_HEADER + memory_size + used) {
        return false;
    }
    size_t journal_size = TF_JOURNAL_MIN;
    while (journal_size < used) {
        journal_size *= 2;
    }
    tf_recording_init(recording, memory_start, nullptr, (size_t)memory_size, journal_size);
    recording->base_tick = base_tick;
    recording->now_tick = now_tick;
    recording->run_count = run_count;
    recording->write_count = write_count;
    recording->dropped_runs = dropped_runs;
    recording->dropped_writes = dropped_writes;
    recording->has_open = has_open;
    recording->open = open;
    recording->first = 0;
    recording->end = used;
    return get(reader, recording->base, (size_t)memory_size)
           && get(reader, recording->journal, (size_t)used);
}

static bool fail(Error *error, Str path, const char *what) {
    error_set(error, "%.*s: %s", STR_PRINT(file_name_of(path)), what);
    return false;
}

bool tf_file_load(Str path, Arena *arena, TfInfo *info, TfRecording *recording,
                  Error *error) {
    return tf_file_load_with(path, arena, info, recording, nullptr, error);
}

bool tf_file_load_with(Str path, Arena *arena, TfInfo *info, TfRecording *recording,
                       TfScreens *screens, Error *error) {
    FileProblem problem;
    Reader reader = { 0 };
    if (!file_open(path, FILE_OPEN_READ, &reader.file, &problem)) {
        error_set(error, "nao foi possivel abrir %.*s", STR_PRINT(path));
        return false;
    }
    uint64_t end;
    uint64_t start;
    bool can_seek = file_seek(reader.file, 0, FILE_SEEK_FROM_END, &end)
                    && file_seek(reader.file, 0, FILE_SEEK_FROM_START, &start);
    reader.size = end;
    memset(recording, 0, sizeof *recording);
    tf_info_init(info, arena);
    if (screens != nullptr) {
        tf_screens_init(screens, SIZE_MAX);
    }

    uint8_t head[12];
    bool is_ok = can_seek && get(&reader, head, sizeof head)
                 && memcmp(head, MAGIC, sizeof MAGIC) == 0;
    if (!is_ok) {
        file_close(reader.file);
        return fail(error, path, "nao e uma gravacao do TimeFlow");
    }
    uint32_t version = (uint32_t)head[8] | (uint32_t)head[9] << 8 | (uint32_t)head[10] << 16
                       | (uint32_t)head[11] << 24;
    if (version > TF_FILE_VERSION) {
        file_close(reader.file);
        error_set(error, "%.*s: gravacao da versao %u do formato; este asmdbg le ate a %u: "
                  "atualize o asmdbg", STR_PRINT(file_name_of(path)), version, TF_FILE_VERSION);
        return false;
    }

    bool has_info = false;
    bool has_end = false;
    while (is_ok && !has_end) {
        uint8_t chunk[12];
        if (!get(&reader, chunk, sizeof chunk)) {
            is_ok = false;
            break;
        }
        uint64_t size = 0;
        for (int i = 7; i >= 0; i--) {
            size = size << 8 | chunk[4 + i];
        }
        if (size > reader.size - reader.position) {
            is_ok = false;
            break;
        }
        Str tag = { (const char *)chunk, 4 };
        if (str_equal(tag, STR_LIT("END "))) {
            has_end = true;
        } else if (str_equal(tag, STR_LIT("RECD"))) {
            if (recording->journal != nullptr) {
                tf_recording_free(recording);
            }
            is_ok = read_recording(&reader, size, recording);
        } else if (str_equal(tag, STR_LIT("SCRN")) && screens != nullptr) {
            is_ok = read_screens(&reader, size, screens);
        } else if (str_equal(tag, STR_LIT("INFO")) || str_equal(tag, STR_LIT("SRCS"))
                   || str_equal(tag, STR_LIT("LINE")) || str_equal(tag, STR_LIT("SYMB"))
                   || str_equal(tag, STR_LIT("FACT")) || str_equal(tag, STR_LIT("MARK"))
                   || str_equal(tag, STR_LIT("FRAM")) || str_equal(tag, STR_LIT("JUMP"))
                   || str_equal(tag, STR_LIT("OUTS")) || str_equal(tag, STR_LIT("HIDW"))
                   || str_equal(tag, STR_LIT("VIEW"))) {
            uint8_t *payload = arena_alloc(arena, (size_t)size + 1);
            Cursor cursor = { payload, (size_t)size, 0, get(&reader, payload, (size_t)size) };
            if (str_equal(tag, STR_LIT("INFO"))) {
                read_info(&cursor, info);
                has_info = true;
            } else if (str_equal(tag, STR_LIT("SRCS"))) {
                read_sources(&cursor, info);
            } else if (str_equal(tag, STR_LIT("LINE"))) {
                read_lines(&cursor, info);
            } else if (str_equal(tag, STR_LIT("SYMB"))) {
                read_symbols(&cursor, info);
            } else if (str_equal(tag, STR_LIT("FACT"))) {
                read_facts(&cursor, info);
            } else if (str_equal(tag, STR_LIT("FRAM"))) {
                read_frame(&cursor, info);
            } else if (str_equal(tag, STR_LIT("JUMP"))) {
                read_jumps(&cursor, info);
            } else if (str_equal(tag, STR_LIT("OUTS"))) {
                read_outside(&cursor, info);
            } else if (str_equal(tag, STR_LIT("HIDW"))) {
                read_hidden(&cursor, info);
            } else if (str_equal(tag, STR_LIT("VIEW"))) {
                Str text = take_str(&cursor);
                if (cursor.is_ok) {
                    tf_info_set_view(info, text);
                }
            } else {
                read_marks(&cursor, info);
            }
            is_ok = cursor.is_ok;
        } else {
            uint64_t ignored;
            is_ok = file_seek(reader.file, (int64_t)size, FILE_SEEK_FROM_CURRENT, &ignored);
            reader.position += size;
        }
    }
    file_close(reader.file);
    if (!is_ok || !has_end || !has_info || recording->journal == nullptr) {
        if (recording->journal != nullptr) {
            tf_recording_free(recording);
        }
        if (screens != nullptr) {
            tf_screens_free(screens);
        }
        return fail(error, path, "gravacao incompleta ou corrompida");
    }
    tf_info_finish(info);
    return true;
}
