/*
 * nasm/objfile.c — reading the symbols of COFF and ELF64 objects. See objfile.h.
 *
 * Layouts: Microsoft PE/COFF specification, "COFF File Header", "Section Table" and "COFF
 * Symbol Table"; System V ABI, "ELF Header", "Sections" and "Symbol Table". Both are
 * little-endian here (x86-64).
 */
#include "nasm/objfile.h"

#include <string.h>

const Str NASM_OBJECT_ABSOLUTE = { "*abs*", 5 };
const Str NASM_OBJECT_UNDEFINED = { "*und*", 5 };

/* ------------------------------------------------------------------ reading bytes */

typedef struct {
    Str data;
    bool is_truncated;          /* some read went past the end */
} Reader;

static uint64_t read_number(Reader *reader, uint64_t offset, int size) {
    if (offset > reader->data.length || reader->data.length - offset < (uint64_t)size) {
        reader->is_truncated = true;
        return 0;
    }
    const uint8_t *bytes = (const uint8_t *)reader->data.data + offset;
    uint64_t value = 0;
    for (int i = size - 1; i >= 0; i--) {
        value = value << 8 | bytes[i];
    }
    return value;
}

static uint16_t read16(Reader *reader, uint64_t offset) {
    return (uint16_t)read_number(reader, offset, 2);
}

static uint32_t read32(Reader *reader, uint64_t offset) {
    return (uint32_t)read_number(reader, offset, 4);
}

static uint64_t read64(Reader *reader, uint64_t offset) {
    return read_number(reader, offset, 8);
}

/* The text from `offset` up to its '\0'. */
static Str read_cstr(Reader *reader, uint64_t offset) {
    if (offset >= reader->data.length) {
        reader->is_truncated = true;
        return STR_LIT("");
    }
    size_t end = (size_t)offset;
    while (end < reader->data.length && reader->data.data[end] != '\0') {
        end += 1;
    }
    if (end == reader->data.length) {
        reader->is_truncated = true;
    }
    return str_slice(reader->data, (size_t)offset, end);
}

/* A fixed field of up to `size` bytes padded with '\0'. */
static Str read_padded(Reader *reader, uint64_t offset, size_t size) {
    if (offset > reader->data.length || reader->data.length - offset < size) {
        reader->is_truncated = true;
        return STR_LIT("");
    }
    Str field = str_slice(reader->data, (size_t)offset, (size_t)offset + size);
    while (field.length > 0 && field.data[field.length - 1] == '\0') {
        field.length -= 1;
    }
    return field;
}

/* ------------------------------------------------------------------ the result */

static void init_object(NasmObject *object, Arena *arena) {
    vec_init(&object->sections, arena, sizeof(NasmObjectSection));
    vec_init(&object->symbols, arena, sizeof(NasmObjectSymbol));
    map_init(&object->symbol_index, arena);
}

static void put_section(NasmObject *object, Str name, uint64_t size) {
    for (size_t i = 0; i < object->sections.count; i++) {
        NasmObjectSection *section = vec_at(&object->sections, i);
        if (str_equal(section->name, name)) {
            section->size = size;
            return;
        }
    }
    *(NasmObjectSection *)vec_push(&object->sections) = (NasmObjectSection){ name, size };
}

static void put_symbol(NasmObject *object, Str name, Str section, uint64_t value,
                       bool is_global) {
    uintptr_t found = (uintptr_t)map_get(&object->symbol_index, name);
    if (found != 0) {
        NasmObjectSymbol *symbol = vec_at(&object->symbols, found - 1);
        symbol->section = section;
        symbol->value = value;
        symbol->is_global |= is_global;
        return;
    }
    *(NasmObjectSymbol *)vec_push(&object->symbols) =
        (NasmObjectSymbol){ name, section, value, is_global };
    map_put(&object->symbol_index, name, (void *)(uintptr_t)object->symbols.count);
}

/* ------------------------------------------------------------------ COFF */

constexpr uint32_t COFF_SYMBOL_SIZE = 18;
constexpr uint8_t COFF_CLASS_EXTERNAL = 2;
constexpr uint8_t COFF_CLASS_STATIC = 3;
constexpr uint8_t COFF_CLASS_FILE = 103;

/* A COFF name: inline, or "/offset" (sections) or four zero bytes and an offset (symbols)
   into the string table. */
static Str coff_symbol_name(Reader *reader, uint64_t entry, uint64_t strings) {
    if (read32(reader, entry) == 0) {
        return read_cstr(reader, strings + read32(reader, entry + 4));
    }
    return read_padded(reader, entry, 8);
}

static bool read_coff(Arena *arena, Reader *reader, NasmObject *object) {
    uint16_t section_count = read16(reader, 2);
    uint32_t symbol_table = read32(reader, 8);
    uint32_t symbol_count = read32(reader, 12);
    uint16_t optional_size = read16(reader, 16);
    uint64_t strings = symbol_table + (uint64_t)symbol_count * COFF_SYMBOL_SIZE;

    Str *names = arena_alloc(arena, (section_count + 1u) * sizeof(Str));
    for (uint16_t k = 0; k < section_count; k++) {
        uint64_t header = 20 + optional_size + 40u * k;
        Str name = read_padded(reader, header, 8);
        if (str_starts_with(name, STR_LIT("/"))) {
            uint64_t offset = 0;
            for (size_t i = 1; i < name.length && name.data[i] >= '0' && name.data[i] <= '9'; i++) {
                offset = offset * 10 + (uint64_t)(name.data[i] - '0');
            }
            name = read_cstr(reader, strings + offset);
        }
        names[k] = name;
        put_section(object, name, read32(reader, header + 16));
    }

    for (uint32_t k = 0; k < symbol_count && !reader->is_truncated;) {
        uint64_t entry = symbol_table + (uint64_t)k * COFF_SYMBOL_SIZE;
        Str name = coff_symbol_name(reader, entry, strings);
        uint32_t value = read32(reader, entry + 8);
        int16_t section_number = (int16_t)read16(reader, entry + 12);
        uint8_t storage_class = (uint8_t)read_number(reader, entry + 16, 1);
        uint8_t aux_count = (uint8_t)read_number(reader, entry + 17, 1);
        k += 1u + aux_count;
        bool is_section_symbol = storage_class == COFF_CLASS_STATIC && aux_count > 0
                                 && section_number > 0 && section_number <= section_count
                                 && str_equal(name, names[section_number - 1]);
        if (storage_class == COFF_CLASS_FILE || is_section_symbol
            || str_equal(name, STR_LIT(".absolut"))) {
            continue;
        }
        Str section;
        if (section_number == 0) {
            section = NASM_OBJECT_UNDEFINED;
        } else if (section_number == -1) {
            section = NASM_OBJECT_ABSOLUTE;
        } else if (section_number > 0 && section_number <= section_count) {
            section = names[section_number - 1];
        } else {
            continue;
        }
        put_symbol(object, name, section, value,
                   storage_class == COFF_CLASS_EXTERNAL && section_number > 0);
    }
    return !reader->is_truncated;
}

/* ------------------------------------------------------------------ ELF64 */

constexpr uint32_t ELF_PROGBITS = 1;
constexpr uint32_t ELF_SYMTAB = 2;
constexpr uint32_t ELF_NOBITS = 8;
constexpr uint8_t ELF_TYPE_SECTION = 3;
constexpr uint8_t ELF_TYPE_FILE = 4;
constexpr uint8_t ELF_BIND_GLOBAL = 1;
constexpr uint16_t ELF_INDEX_ABSOLUTE = 0xFFF1;
constexpr uint16_t ELF_INDEX_RESERVED = 0xFF00;
constexpr uint64_t ELF_SYMBOL_SIZE = 24;

typedef struct {
    uint32_t name;
    uint32_t type;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
} ElfSection;

static bool read_elf64(Arena *arena, Reader *reader, NasmObject *object) {
    uint64_t header_table = read64(reader, 0x28);
    uint16_t header_size = read16(reader, 0x3A);
    uint16_t section_count = read16(reader, 0x3C);
    uint16_t names_index = read16(reader, 0x3E);
    ElfSection *sections = arena_alloc(arena, (section_count + 1u) * sizeof(ElfSection));
    for (uint16_t i = 0; i < section_count; i++) {
        uint64_t header = header_table + (uint64_t)i * header_size;
        sections[i] = (ElfSection){
            .name = read32(reader, header),
            .type = read32(reader, header + 4),
            .offset = read64(reader, header + 24),
            .size = read64(reader, header + 32),
            .link = read32(reader, header + 40),
        };
    }
    if (reader->is_truncated || names_index >= section_count) {
        return false;
    }
    Str *names = arena_alloc(arena, (section_count + 1u) * sizeof(Str));
    for (uint16_t i = 0; i < section_count; i++) {
        names[i] = read_cstr(reader, sections[names_index].offset + sections[i].name);
        if ((sections[i].type == ELF_PROGBITS || sections[i].type == ELF_NOBITS)
            && names[i].length > 0) {
            put_section(object, names[i], sections[i].size);
        }
    }
    for (uint16_t i = 0; i < section_count; i++) {
        if (sections[i].type != ELF_SYMTAB || sections[i].link >= section_count) {
            continue;
        }
        uint64_t strings = sections[sections[i].link].offset;
        for (uint64_t k = 1; k < sections[i].size / ELF_SYMBOL_SIZE; k++) {
            uint64_t entry = sections[i].offset + k * ELF_SYMBOL_SIZE;
            uint8_t info = (uint8_t)read_number(reader, entry + 4, 1);
            uint16_t index = read16(reader, entry + 6);
            uint8_t type = info & 0xF;
            if (type == ELF_TYPE_SECTION || type == ELF_TYPE_FILE) {
                continue;
            }
            Str section;
            if (index == 0) {
                section = NASM_OBJECT_UNDEFINED;
            } else if (index == ELF_INDEX_ABSOLUTE) {
                section = NASM_OBJECT_ABSOLUTE;
            } else if (index < ELF_INDEX_RESERVED && index < section_count) {
                section = names[index];
            } else {
                continue;
            }
            Str name = read_cstr(reader, strings + read32(reader, entry));
            put_symbol(object, name, section, read64(reader, entry + 8),
                       (info >> 4) == ELF_BIND_GLOBAL && index != 0);
        }
    }
    return !reader->is_truncated;
}

bool nasm_object_read(Arena *arena, Str data, NasmObject *object, Error *error) {
    init_object(object, arena);
    Reader reader = { data, false };
    bool is_elf = data.length >= 4 && memcmp(data.data, "\x7f" "ELF", 4) == 0;
    bool ok = is_elf ? read_elf64(arena, &reader, object) : read_coff(arena, &reader, object);
    if (!ok) {
        error_set(error, "objeto truncado ou invalido");
    }
    return ok;
}
