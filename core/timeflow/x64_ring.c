/*
 * timeflow/x64_ring.c — see x64_ring.h.
 */
#include "timeflow/x64_ring.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"

/* ------------------------------------------------------------------ little-endian */

static uint16_t get_u16(const uint8_t *at) {
    return (uint16_t)(at[0] | at[1] << 8);
}

static uint32_t get_u32(const uint8_t *at) {
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16
           | (uint32_t)at[3] << 24;
}

static uint64_t get_u64(const uint8_t *at) {
    return (uint64_t)get_u32(at) | (uint64_t)get_u32(at + 4) << 32;
}

/* ------------------------------------------------------------------ the executable */

typedef struct {
    char name[9];
    uint32_t virtual_size;
    uint32_t rva;
    uint32_t raw_size;
    uint32_t raw_offset;
    uint32_t characteristics;
} PeSection;

typedef struct {
    Str bytes;
    PeSection *sections;
    size_t section_count;
    uint32_t symbol_table;
    uint32_t symbol_count;
} PeFile;

constexpr uint32_t SCN_MEM_WRITE = 0x80000000u;
constexpr uint32_t SCN_MEM_EXECUTE = 0x20000000u;

static bool pe_read(Arena *arena, Str bytes, PeFile *pe, Error *error) {
    const uint8_t *data = (const uint8_t *)bytes.data;
    memset(pe, 0, sizeof *pe);
    pe->bytes = bytes;
    if (bytes.length < 0x40 || data[0] != 'M' || data[1] != 'Z') {
        error_set(error, "nao e um executavel do Windows");
        return false;
    }
    uint32_t nt = get_u32(data + 0x3C);
    if ((uint64_t)nt + 24 > bytes.length || memcmp(data + nt, "PE\0\0", 4) != 0) {
        error_set(error, "nao e um executavel do Windows");
        return false;
    }
    const uint8_t *file_header = data + nt + 4;
    pe->section_count = get_u16(file_header + 2);
    pe->symbol_table = get_u32(file_header + 8);
    pe->symbol_count = get_u32(file_header + 12);
    uint64_t table = (uint64_t)nt + 24 + get_u16(file_header + 16);
    if (table + 40 * (uint64_t)pe->section_count > bytes.length) {
        error_set(error, "executavel cortado");
        return false;
    }
    pe->sections = arena_alloc(arena, (pe->section_count + 1) * sizeof(PeSection));
    for (size_t i = 0; i < pe->section_count; i++) {
        const uint8_t *entry = data + table + 40 * i;
        PeSection *section = &pe->sections[i];
        memset(section->name, 0, sizeof section->name);
        memcpy(section->name, entry, 8);
        section->virtual_size = get_u32(entry + 8);
        section->rva = get_u32(entry + 12);
        section->raw_size = get_u32(entry + 16);
        section->raw_offset = get_u32(entry + 20);
        section->characteristics = get_u32(entry + 36);
    }
    return true;
}

static const PeSection *pe_section(const PeFile *pe, const char *name) {
    for (size_t i = 0; i < pe->section_count; i++) {
        if (strcmp(pe->sections[i].name, name) == 0) {
            return &pe->sections[i];
        }
    }
    return nullptr;
}

/* The section's bytes in the file (its initialized part). */
static Str pe_section_bytes(const PeFile *pe, const PeSection *section) {
    uint64_t size = section->virtual_size < section->raw_size ? section->virtual_size
                                                              : section->raw_size;
    if ((uint64_t)section->raw_offset + size > pe->bytes.length) {
        return (Str){ 0 };
    }
    return str_slice(pe->bytes, section->raw_offset, section->raw_offset + size);
}

/* The file bytes of [rva, rva + size) (empty when no section holds them). */
static Str pe_rva_bytes(const PeFile *pe, uint64_t rva, uint64_t size) {
    for (size_t i = 0; i < pe->section_count; i++) {
        const PeSection *section = &pe->sections[i];
        if (rva >= section->rva && rva + size <= (uint64_t)section->rva + section->raw_size) {
            uint64_t at = section->raw_offset + (rva - section->rva);
            return at + size <= pe->bytes.length ? str_slice(pe->bytes, at, at + size)
                                                 : (Str){ 0 };
        }
    }
    return (Str){ 0 };
}

/* The NUL-terminated name at `rva` (empty if none). */
static Str pe_rva_name(const PeFile *pe, uint64_t rva) {
    for (size_t i = 0; i < pe->section_count; i++) {
        const PeSection *section = &pe->sections[i];
        if (rva >= section->rva && rva < (uint64_t)section->rva + section->raw_size) {
            uint64_t at = section->raw_offset + (rva - section->rva);
            uint64_t end = section->raw_offset + section->raw_size;
            end = end < pe->bytes.length ? end : pe->bytes.length;
            uint64_t stop = at;
            while (stop < end && pe->bytes.data[stop] != 0) {
                stop++;
            }
            return stop < end ? str_slice(pe->bytes, at, stop) : (Str){ 0 };
        }
    }
    return (Str){ 0 };
}

/* The functions the program imports by name, with their DLL (import directory of a PE32+
   file: descriptors of 20 bytes, then 8-byte thunks of hint/name RVAs). */
static void read_imports(Arena *arena, const PeFile *pe, Map *imports) {
    map_init(imports, arena);
    const uint8_t *data = (const uint8_t *)pe->bytes.data;
    uint32_t nt = get_u32(data + 0x3C);
    uint64_t optional = (uint64_t)nt + 24;
    if (optional + 128 > pe->bytes.length || get_u16(data + optional) != 0x20B) {
        return;
    }
    uint32_t directory = get_u32(data + optional + 120);   /* data directory 1 */
    for (uint64_t at = directory; directory != 0; at += 20) {
        Str entry = pe_rva_bytes(pe, at, 20);
        if (entry.length == 0) {
            return;
        }
        const uint8_t *descriptor = (const uint8_t *)entry.data;
        uint32_t lookup = get_u32(descriptor);
        uint32_t name = get_u32(descriptor + 12);
        uint32_t thunks = get_u32(descriptor + 16);
        if (name == 0 && thunks == 0) {
            return;
        }
        Str *library = arena_alloc(arena, sizeof *library);
        *library = str_copy(arena, pe_rva_name(pe, name));
        for (uint64_t t = lookup != 0 ? lookup : thunks;; t += 8) {
            Str thunk = pe_rva_bytes(pe, t, 8);
            uint64_t value = thunk.length == 8 ? get_u64((const uint8_t *)thunk.data) : 0;
            if (value == 0) {
                break;
            }
            if ((value >> 63) == 0) {
                Str function = pe_rva_name(pe, (value & 0x7FFFFFFFu) + 2);
                if (function.length > 0) {
                    map_put(imports, str_copy(arena, function), library);
                }
            }
        }
    }
}

Str tfx_map_import_library(const TfxMap *map, Str name) {
    if (str_starts_with(name, STR_LIT("__imp_"))) {
        name = str_slice(name, 6, name.length);
    }
    const Str *library = map_get(&map->imports, name);
    return library != nullptr ? *library : (Str){ 0 };
}

constexpr uint8_t STORAGE_FILE = 103;     /* IMAGE_SYM_CLASS_FILE */
constexpr uint32_t MAX_ADDED_BEFORE = 256; /* bytes the instrumentation puts before an
                                              instruction, at most */

static int compare_symbols(const void *a, const void *b) {
    const TfxSymbol *x = a;
    const TfxSymbol *y = b;
    return x->rva < y->rva ? -1 : x->rva > y->rva ? 1 : 0;
}

/* The named data of the writable sections (`want` = SCN_MEM_WRITE) or the labels of the code
   (SCN_MEM_EXECUTE), from the COFF symbol table ld keeps. */
static void read_symbols(Arena *arena, const PeFile *pe, uint32_t want, Vec *symbols) {
    vec_init(symbols, arena, sizeof(TfxSymbol));
    const uint8_t *data = (const uint8_t *)pe->bytes.data;
    uint64_t start = pe->symbol_table;
    uint64_t strings = start + 18 * (uint64_t)pe->symbol_count;
    if (start == 0 || strings + 4 > pe->bytes.length) {
        return;
    }
    uint64_t strings_size = get_u32(data + strings);
    uint32_t object = 0;
    for (uint32_t i = 0; i < pe->symbol_count; i++) {
        const uint8_t *entry = data + start + 18 * (uint64_t)i;
        int16_t section_number = (int16_t)get_u16(entry + 12);
        uint8_t storage = entry[16];
        uint8_t aux = entry[17];
        i += aux;
        /* ld keeps each object's symbols after a .file record of their own */
        object += storage == STORAGE_FILE;
        if (section_number <= 0 || (size_t)section_number > pe->section_count
            || (storage != 2 && storage != 3)) {
            continue;
        }
        const PeSection *section = &pe->sections[section_number - 1];
        if ((section->characteristics & want) == 0
            || (want == SCN_MEM_EXECUTE && (section->characteristics & SCN_MEM_WRITE) != 0)) {
            continue;
        }
        Str name;
        if (get_u32(entry) == 0) {
            uint64_t offset = strings + get_u32(entry + 4);
            if (get_u32(entry + 4) >= strings_size || offset >= pe->bytes.length) {
                continue;
            }
            name = str_from_cstr((const char *)data + offset);
        } else {
            size_t length = 0;
            while (length < 8 && entry[length] != 0) {
                length++;
            }
            name = (Str){ (const char *)entry, length };
        }
        if (name.length == 0 || name.data[0] == '.' || str_starts_with(name, STR_LIT("..@"))) {
            continue;
        }
        *(TfxSymbol *)vec_push(symbols) = (TfxSymbol){
            .name = str_copy(arena, name),
            .rva = section->rva + get_u32(entry + 8),
            .size = section->rva + section->virtual_size,      /* the end, for now */
            .object = object,
        };
    }
    qsort(symbols->items, symbols->count, sizeof(TfxSymbol), compare_symbols);
    for (size_t i = 0; i < symbols->count; i++) {
        TfxSymbol *symbol = vec_at(symbols, i);
        uint32_t end = symbol->size;
        for (size_t j = i + 1; j < symbols->count; j++) {
            const TfxSymbol *next = vec_at(symbols, j);
            if (next->rva > symbol->rva) {
                end = next->rva < end ? next->rva : end;
                break;
            }
        }
        symbol->size = end > symbol->rva ? end - symbol->rva : 1;
    }
}

/* ------------------------------------------------------------------ the map */

static int compare_blocks(const void *a, const void *b) {
    const TfxBlock *x = a;
    const TfxBlock *y = b;
    return x->rva < y->rva ? -1 : x->rva > y->rva ? 1 : 0;
}

static bool read_map(Arena *arena, Str bytes, TfxMap *map, Error *error) {
    const uint8_t *data = (const uint8_t *)bytes.data;
    for (uint64_t at = 0; at + 20 <= bytes.length;) {
        if (get_u32(data + at) != TFX_MAP_MAGIC) {
            at += 4;
            continue;
        }
        uint64_t part = get_u32(data + at + 4);
        uint32_t files = get_u32(data + at + 8);
        uint32_t instructions = get_u32(data + at + 12);
        uint64_t end = at + part;
        if (part < 20 || end > bytes.length) {
            error_set(error, "secao .tfmap corrompida");
            return false;
        }
        uint64_t p = at + 20;
        uint32_t file_base = (uint32_t)map->files.count;
        for (uint32_t f = 0; f < files && p + 4 <= end; f++) {
            uint32_t length = get_u32(data + p);
            if (p + 4 + length > end) {
                error_set(error, "secao .tfmap corrompida");
                return false;
            }
            *(Str *)vec_push(&map->files) = str_copy(arena, (Str){ (const char *)data + p + 4,
                                                                   length });
            p += 4 + (length + 3) / 4 * 4;
        }
        if (p + 16 * (uint64_t)instructions > end) {
            error_set(error, "secao .tfmap corrompida");
            return false;
        }
        size_t first = map->instructions.count;
        for (uint32_t k = 0; k < instructions; k++) {
            const uint8_t *entry = data + p + 16 * (uint64_t)k;
            TfxInstruction instruction = {
                .rva = get_u32(entry),
                .file = file_base + get_u32(entry + 4),
                .line = (int32_t)get_u32(entry + 8),
                .flags = get_u32(entry + 12),
                .size = 1,
            };
            if (k > 0) {
                TfxInstruction *previous = vec_at(&map->instructions, map->instructions.count - 1);
                if (instruction.rva > previous->rva) {
                    previous->size = instruction.rva - previous->rva;
                }
            }
            if ((instruction.flags & TFX_INSTRUCTION_BLOCK) != 0 || k == 0) {
                *(TfxBlock *)vec_push(&map->blocks) = (TfxBlock){
                    .rva = instruction.rva, .first = (uint32_t)map->instructions.count };
            }
            TfxBlock *block = vec_at(&map->blocks, map->blocks.count - 1);
            block->count += 1;
            map->unseen += (instruction.flags & TFX_INSTRUCTION_UNSEEN) != 0;
            *(TfxInstruction *)vec_push(&map->instructions) = instruction;
        }
        (void)first;
        at = (end + 3) / 4 * 4;
    }
    qsort(map->blocks.items, map->blocks.count, sizeof(TfxBlock), compare_blocks);
    return true;
}

Str tfx_unit_name(Arena *arena, Str name, Str source) {
    Str stem = file_name_of(source);
    for (size_t i = stem.length; i > 0; i--) {
        if (stem.data[i - 1] == '.') {
            stem.length = i - 1;
            break;
        }
    }
    return str_format(arena, "%.*s@%.*s", STR_PRINT(name), STR_PRINT(stem));
}

static int compare_rvas(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* A code label stands before the instrumentation added in front of its instruction (the
   block record, the frame call): moves it to that instruction, where runs start. */
static void move_labels_to_instructions(Arena *arena, const TfxMap *map, Vec *code) {
    size_t count = map->instructions.count;
    uint32_t *rvas = arena_alloc(arena, (count + 1) * sizeof *rvas);
    for (size_t i = 0; i < count; i++) {
        rvas[i] = ((const TfxInstruction *)vec_at(&map->instructions, i))->rva;
    }
    qsort(rvas, count, sizeof *rvas, compare_rvas);
    for (size_t i = 0; i < code->count; i++) {
        TfxSymbol *symbol = vec_at(code, i);
        size_t low = 0;
        size_t high = count;
        while (low < high) {
            size_t middle = (low + high) / 2;
            if (rvas[middle] < symbol->rva) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        if (low < count && rvas[low] - symbol->rva < MAX_ADDED_BEFORE) {
            uint32_t moved = rvas[low] - symbol->rva;
            symbol->rva += moved;
            symbol->size = symbol->size > moved ? symbol->size - moved : 1;
        }
    }
}

/* The source of each object: the file of the instructions its code labels start (none for
   an object without instrumented code). */
static Str object_source(const TfxMap *map, const Vec *code, uint32_t object) {
    for (size_t i = 0; i < code->count; i++) {
        const TfxSymbol *symbol = vec_at(code, i);
        const TfxBlock *block = symbol->object == object ? tfx_map_block(map, symbol->rva)
                                                         : nullptr;
        if (block != nullptr) {
            const TfxInstruction *first = vec_at(&map->instructions, block->first);
            if (first->file < map->files.count) {
                return *(Str *)vec_at(&map->files, first->file);
            }
        }
    }
    return (Str){ 0 };
}

/* A name defined by more than one object gets, in each, the name of its unit appended
   (`counter@game`), or its object number when the object has no project code. */
static void name_repeated_symbols(Arena *arena, const TfxMap *map, Vec *data, Vec *code) {
    Map count;                  /* name -> number of objects that define it (as uintptr_t) */
    map_init(&count, arena);
    Vec *lists[] = { data, code };
    for (size_t l = 0; l < 2; l++) {
        for (size_t i = 0; i < lists[l]->count; i++) {
            Str name = ((TfxSymbol *)vec_at(lists[l], i))->name;
            map_put(&count, name, (void *)((uintptr_t)map_get(&count, name) + 1));
        }
    }
    for (size_t l = 0; l < 2; l++) {
        for (size_t i = 0; i < lists[l]->count; i++) {
            TfxSymbol *symbol = vec_at(lists[l], i);
            if ((uintptr_t)map_get(&count, symbol->name) < 2) {
                continue;
            }
            Str source = object_source(map, code, symbol->object);
            symbol->name = source.length > 0
                               ? tfx_unit_name(arena, symbol->name, source)
                               : str_format(arena, "%.*s@%u", STR_PRINT(symbol->name),
                                            symbol->object);
        }
    }
}

bool tfx_map_load(Arena *arena, Str program, TfxMap *map, Error *error) {
    memset(map, 0, sizeof *map);
    map->program = file_full_path(arena, program);
    vec_init(&map->files, arena, sizeof(Str));
    vec_init(&map->instructions, arena, sizeof(TfxInstruction));
    vec_init(&map->blocks, arena, sizeof(TfxBlock));
    vec_init(&map->symbols, arena, sizeof(TfxSymbol));
    Str bytes;
    PeFile pe;
    if (!file_read_all(arena, map->program, &bytes, error) || !pe_read(arena, bytes, &pe, error)) {
        return false;
    }
    const PeSection *section = pe_section(&pe, ".tfmap");
    if (section == nullptr) {
        error_set(error, "%.*s nao foi compilado para o TimeFlow (sem a secao .tfmap)",
                  STR_PRINT(file_name_of(map->program)));
        return false;
    }
    if (!read_map(arena, pe_section_bytes(&pe, section), map, error)) {
        return false;
    }
    read_symbols(arena, &pe, SCN_MEM_WRITE, &map->symbols);
    read_imports(arena, &pe, &map->imports);
    /* The labels of the project's code only (the CRT's are many and never run in a tick). */
    Vec code;
    read_symbols(arena, &pe, SCN_MEM_EXECUTE, &code);
    vec_init(&map->code_symbols, arena, sizeof(TfxSymbol));
    uint32_t low = UINT32_MAX;
    uint32_t high = 0;
    for (size_t i = 0; i < map->instructions.count; i++) {
        uint32_t rva = ((const TfxInstruction *)vec_at(&map->instructions, i))->rva;
        low = rva < low ? rva : low;
        high = rva > high ? rva : high;
    }
    for (size_t i = 0; i < code.count; i++) {
        const TfxSymbol *symbol = vec_at(&code, i);
        if (symbol->rva <= high && symbol->rva + symbol->size > low) {
            *(TfxSymbol *)vec_push(&map->code_symbols) = *symbol;
        }
    }
    move_labels_to_instructions(arena, map, &map->code_symbols);
    name_repeated_symbols(arena, map, &map->symbols, &map->code_symbols);
    return true;
}

const TfxBlock *tfx_map_block(const TfxMap *map, uint32_t rva) {
    size_t low = 0;
    size_t high = map->blocks.count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        const TfxBlock *block = vec_at(&map->blocks, middle);
        if (block->rva < rva) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low < map->blocks.count) {
        const TfxBlock *block = vec_at(&map->blocks, low);
        if (block->rva == rva) {
            return block;
        }
    }
    return nullptr;
}

/* ------------------------------------------------------------------ the ring */

Str tfx_ring_name(Arena *arena, uint32_t process_id) {
    return str_format(arena, "Local\\asmdbg-timeflow-%u", process_id);
}

bool tfx_ring_open(Str name, TfxRing *ring, Error *error) {
    memset(ring, 0, sizeof *ring);
    if (!shared_memory_open(name, &ring->memory, error)) {
        return false;
    }
    TfxHeader *header = (TfxHeader *)ring->memory.view;
    if (ring->memory.size < sizeof(TfxHeader) || header->magic != TFX_MAGIC) {
        shared_memory_close(&ring->memory);
        error_set(error, "a gravacao ainda nao comecou");
        return false;
    }
    if (header->error == TFX_ERROR_SLOTS) {
        shared_memory_close(&ring->memory);
        error_set(error, "o programa ja usa os slots TLS 60-63 que o TimeFlow precisa");
        return false;
    }
    if (header->version != TFX_VERSION) {
        shared_memory_close(&ring->memory);
        error_set(error, "versao da gravacao desconhecida: %u", header->version);
        return false;
    }
    ring->header = header;
    return true;
}

void tfx_ring_close(TfxRing *ring) {
    shared_memory_close(&ring->memory);
    ring->header = nullptr;
}

uint64_t tfx_frame_painted_by(const TfxHeader *header, uint64_t counter) {
    const TfxMoments *moments = header->painted.count > 0 ? &header->painted : &header->began;
    uint64_t count = moments->count;
    /* the program may be writing the next entry, over the oldest one */
    uint64_t oldest = count >= TFX_MOMENTS ? count - TFX_MOMENTS + 1 : 0;
    for (uint64_t n = count; n > oldest; n--) {
        if (moments->time[(n - 1) % TFX_MOMENTS] <= counter) {
            return moments->frame[(n - 1) % TFX_MOMENTS];
        }
    }
    return oldest > 0 ? moments->frame[oldest % TFX_MOMENTS] : 0;
}

typedef struct {
    TfRecording *recording;
    const TfxMap *map;
    uint64_t image_base;
    const TfxBlock *block;      /* the block running, nullptr before the first */
    uint64_t block_tick;
    uint32_t next;              /* the next instruction of the block to look at for a write */
    TfxReadStats *stats;
    Arena scratch;
    const TfxOutside *outside;  /* to put into the journal, by tick */
    size_t outside_count;
    size_t outside_next;
} Reader;

/* The outside writes whose pause has come (the next instruction is that tick or later): put
   after every write of the instruction before the pause, so they are seen from it on. */
static void put_outside(Reader *reader) {
    TfRecording *recording = reader->recording;
    while (reader->outside_next < reader->outside_count) {
        const TfxOutside *outside = &reader->outside[reader->outside_next];
        if (outside->tick > recording->now_tick) {
            return;
        }
        if (outside->tick > recording->base_tick) {
            tf_recording_add_write(recording, outside->tick - 1, 0, outside->address,
                                   TF_ORIGIN_OUTSIDE, outside->bytes, outside->size);
        }
        reader->outside_next += 1;
    }
}

/* The instruction of the current block that made the next write or fill (`flag`). */
static const TfxInstruction *next_writer(Reader *reader, uint32_t flag, uint64_t *tick) {
    const TfxBlock *block = reader->block;
    while (block != nullptr && reader->next < block->count) {
        uint32_t index = reader->next++;
        const TfxInstruction *instruction = vec_at(&reader->map->instructions,
                                                   block->first + index);
        if ((instruction->flags & flag) != 0) {
            *tick = reader->block_tick + index;
            return instruction;
        }
    }
    return nullptr;
}

static void put_write(Reader *reader, uint32_t flag, uint64_t address, const uint8_t *bytes,
                      size_t size) {
    uint64_t tick;
    const TfxInstruction *writer = next_writer(reader, flag, &tick);
    reader->stats->writes += 1;
    if (writer == nullptr) {
        reader->stats->orphan_writes += 1;
        tf_recording_patch_base(reader->recording, address, bytes, size);
        return;
    }
    tf_recording_add_write(reader->recording, tick, reader->image_base + writer->rva, address,
                           TF_ORIGIN_PROGRAM, bytes, size);
}

/* A fill of more than this is kept only where it touches the image's memory. */
constexpr uint64_t FILL_LIMIT = 1u << 20;

static void put_fill(Reader *reader, const uint8_t *record) {
    uint64_t element = get_u32(record) & TFX_SIZE_MASK;
    uint64_t address = get_u64(record + 4);
    uint64_t count = get_u64(record + 12);
    uint64_t total = element * count;
    if (element == 0 || element > 8 || count == 0) {
        reader->stats->writes += 1;
        uint64_t tick;
        (void)next_writer(reader, TFX_INSTRUCTION_FILL, &tick);
        return;
    }
    if (total > FILL_LIMIT) {
        const TfRecording *recording = reader->recording;
        uint64_t start = recording->memory_start;
        uint64_t end = start + recording->memory_size;
        uint64_t from = address > start ? address : start;
        uint64_t to = address + total < end ? address + total : end;
        if (from >= to) {
            reader->stats->writes += 1;
            uint64_t tick;
            (void)next_writer(reader, TFX_INSTRUCTION_FILL, &tick);
            return;
        }
        /* Keeps the pattern aligned to the fill's start. */
        from = address + (from - address) / element * element;
        total = to - from;
        address = from;
    }
    uint8_t *bytes = arena_alloc(&reader->scratch, total);
    for (uint64_t i = 0; i < total; i++) {
        bytes[i] = record[20 + i % element];
    }
    put_write(reader, TFX_INSTRUCTION_FILL, address, bytes, total);
    if (total > 64 * 1024) {
        arena_free(&reader->scratch);
        arena_init(&reader->scratch, 64 * 1024);
    }
}

static void read_chunk(Reader *reader, const uint8_t *records, uint64_t used) {
    for (uint64_t at = 0; at + 4 <= used;) {
        uint32_t word = get_u32(records + at);
        uint32_t kind = word & TFX_KIND_MASK;
        uint64_t bytes = 4;
        if (word < TFX_WRITE) {
            reader->stats->blocks += 1;
            const TfxBlock *block = tfx_map_block(reader->map, word);
            if (block == nullptr) {
                reader->stats->unknown_blocks += 1;
                reader->block = nullptr;
            } else {
                const TfxInstruction *first = vec_at(&reader->map->instructions, block->first);
                const TfxInstruction *last = vec_at(&reader->map->instructions,
                                                    block->first + block->count - 1);
                put_outside(reader);
                reader->block = block;
                reader->next = 0;
                reader->block_tick = tf_recording_open_run(
                    reader->recording, 0, reader->image_base + first->rva,
                    reader->image_base + last->rva, block->count);
            }
        } else if (kind == TFX_WRITE) {
            uint64_t size = word & TFX_SIZE_MASK;
            uint64_t padded = (size + 3) / 4 * 4;
            bytes = 12 + (padded < 4 ? 4 : padded);
            if (at + bytes <= used) {
                put_write(reader, TFX_INSTRUCTION_WRITE, get_u64(records + at + 4),
                          records + at + 12, size);
            }
        } else if (kind == TFX_FILL) {
            bytes = 28;
            if (at + bytes <= used) {
                put_fill(reader, records + at);
            }
        } else {
            break;              /* not a record: the rest of the chunk cannot be read */
        }
        at += bytes;
    }
}

typedef struct {
    uint64_t sequence;
    uint64_t index;
} ChunkOrder;

static int compare_chunks(const void *a, const void *b) {
    const ChunkOrder *x = a;
    const ChunkOrder *y = b;
    return x->sequence < y->sequence ? -1 : x->sequence > y->sequence ? 1 : 0;
}

bool tfx_ring_read(const TfxRing *ring, const TfxMap *map, size_t journal_size,
                   TfRecording *recording, TfxReadStats *stats, Error *error) {
    return tfx_ring_read_with(ring, map, journal_size, nullptr, 0, recording, stats, error);
}

bool tfx_ring_read_with(const TfxRing *ring, const TfxMap *map, size_t journal_size,
                        const TfxOutside *outside, size_t outside_count,
                        TfRecording *recording, TfxReadStats *stats, Error *error) {
    memset(stats, 0, sizeof *stats);
    const TfxHeader *header = ring->header;
    const uint8_t *view = ring->memory.view;
    uint64_t span = header->chunk_size + TFX_GUARD_BYTES;
    if (header->base_offset + header->base_size > ring->memory.size
        || header->chunk_offset + header->chunk_count * span > ring->memory.size
        || header->chunk_count > TFX_MAX_CHUNKS) {
        error_set(error, "memoria da gravacao inconsistente");
        return false;
    }
    tf_recording_init(recording, header->base_address, view + header->base_offset,
                      header->base_size, journal_size);
    recording->base_tick = header->base_tick;
    recording->now_tick = header->base_tick;

    ChunkOrder order[TFX_MAX_CHUNKS];
    size_t count = 0;
    for (uint64_t c = 0; c < header->chunk_count; c++) {
        if (header->chunks[c].sequence != 0) {
            order[count++] = (ChunkOrder){ header->chunks[c].sequence, c };
        }
    }
    qsort(order, count, sizeof order[0], compare_chunks);
    Reader reader = { .recording = recording, .map = map, .image_base = header->image_base,
                      .stats = stats, .outside = outside, .outside_count = outside_count };
    arena_init(&reader.scratch, 64 * 1024);
    for (size_t i = 0; i < count; i++) {
        uint64_t c = order[i].index;
        const TfxChunk *chunk = &header->chunks[c];
        uint64_t in_program = header->view + header->chunk_offset + c * span;
        uint64_t used = chunk->used;
        if (c == header->current) {
            uint64_t position = header->position;
            used = position >= in_program && position <= in_program + header->chunk_size
                       ? position - in_program
                       : 0;
        }
        if (i > 0 && chunk->ticks != recording->now_tick) {
            stats->gaps += 1;
        }
        read_chunk(&reader, view + header->chunk_offset + c * span, used);
    }
    put_outside(&reader);
    tf_recording_close_run(recording);
    arena_free(&reader.scratch);
    return true;
}

/* ------------------------------------------------------------------ info */

/* The lines of `text` (Str), without their line breaks. */
static Vec split_lines(Arena *arena, Str text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    size_t at = 0;
    while (at < text.length) {
        size_t end = at;
        while (end < text.length && text.data[end] != '\n') {
            end++;
        }
        *(Str *)vec_push(&lines) = str_slice(text, at, end);
        at = end + 1;
    }
    return lines;
}

void tfx_build_info(const TfxMap *map, uint64_t image_base, TfInfo *info) {
    Arena *arena = info->arena;
    info->machine = STR_LIT("x64");
    info->program = map->program;
    info->root = file_folder_of(map->program);
    Vec texts;
    vec_init(&texts, arena, sizeof(Vec));
    Vec indexes;
    vec_init(&indexes, arena, sizeof(uint32_t));
    for (size_t i = 0; i < map->files.count; i++) {
        Str path = *(Str *)vec_at(&map->files, i);
        Str text;
        Error ignored;
        if (!file_read_all(arena, path, &text, &ignored)) {
            text = (Str){ 0 };
        }
        *(Vec *)vec_push(&texts) = split_lines(arena, text);
        *(uint32_t *)vec_push(&indexes) = tf_info_add_source(info, path, text);
    }
    for (size_t i = 0; i < map->instructions.count; i++) {
        const TfxInstruction *instruction = vec_at(&map->instructions, i);
        if (instruction->file >= map->files.count) {
            continue;
        }
        const Vec *lines = vec_at(&texts, instruction->file);
        Str text = instruction->line >= 1 && (size_t)instruction->line <= lines->count
                       ? str_trim(*(Str *)vec_at(lines, (size_t)instruction->line - 1))
                       : (Str){ 0 };
        tf_info_add_line(info, image_base + instruction->rva, instruction->size,
                         *(uint32_t *)vec_at(&indexes, instruction->file), instruction->line,
                         text);
    }
    for (size_t i = 0; i < map->instructions.count; i++) {
        const TfxInstruction *instruction = vec_at(&map->instructions, i);
        if ((instruction->flags & TFX_INSTRUCTION_JUMP) != 0) {
            tf_info_add_jump(info, image_base + instruction->rva);
        }
        if ((instruction->flags & TFX_INSTRUCTION_FRAME) != 0) {
            info->frame_address = image_base + instruction->rva;
        }
    }
    for (size_t i = 0; i < map->code_symbols.count; i++) {
        const TfxSymbol *symbol = vec_at(&map->code_symbols, i);
        tf_info_add_symbol(info, symbol->name, image_base + symbol->rva, symbol->size);
    }
    for (size_t i = 0; i < map->symbols.count; i++) {
        const TfxSymbol *symbol = vec_at(&map->symbols, i);
        tf_info_add_symbol(info, symbol->name, image_base + symbol->rva, symbol->size);
    }
    tf_info_finish(info);
}
