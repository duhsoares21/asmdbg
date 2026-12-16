/*
 * docs/zip.c — the zip format, from PKWARE's APPNOTE.TXT.
 *
 * A zip archive ends with the "end of central directory" record, which points to the central
 * directory: one header per entry with its name, sizes, CRC and the position of the entry's
 * local header. The local header repeats the name (and may carry a different extra field)
 * before the entry's data, so the data's position is read from it, never computed from the
 * central header. Sizes come from the central directory because entries written with a data
 * descriptor (general purpose bit 3) have zeros in their local header.
 */
#include "docs/zip.h"

#include <string.h>

#include "docs/inflate.h"

constexpr uint32_t END_SIGNATURE = 0x06054b50;
constexpr uint32_t CENTRAL_SIGNATURE = 0x02014b50;
constexpr uint32_t LOCAL_SIGNATURE = 0x04034b50;
constexpr size_t END_RECORD_SIZE = 22;
constexpr size_t CENTRAL_HEADER_SIZE = 46;
constexpr size_t LOCAL_HEADER_SIZE = 30;
constexpr size_t MAX_COMMENT_SIZE = 0xffff;
constexpr uint16_t FLAG_ENCRYPTED = 1;

static uint16_t read_u16(const uint8_t *at) {
    return (uint16_t)(at[0] | at[1] << 8);
}

static uint32_t read_u32(const uint8_t *at) {
    return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/* The end record is the last thing in the file, followed only by a comment of up to 64 KB,
   so it is searched backwards from the end. */
static bool find_end_record(Str bytes, size_t *position) {
    if (bytes.length < END_RECORD_SIZE) {
        return false;
    }
    const uint8_t *data = (const uint8_t *)bytes.data;
    size_t last = bytes.length - END_RECORD_SIZE;
    size_t first = last > MAX_COMMENT_SIZE ? last - MAX_COMMENT_SIZE : 0;
    for (size_t at = last + 1; at-- > first;) {
        if (read_u32(data + at) == END_SIGNATURE) {
            *position = at;
            return true;
        }
    }
    return false;
}

static bool read_central_header(Str bytes, size_t *position, DocsZipEntry *entry, Error *error) {
    const uint8_t *data = (const uint8_t *)bytes.data;
    size_t at = *position;
    if (bytes.length - at < CENTRAL_HEADER_SIZE || read_u32(data + at) != CENTRAL_SIGNATURE) {
        error_set(error, "damaged zip archive: central directory");
        return false;
    }
    size_t name_length = read_u16(data + at + 28);
    size_t extra_length = read_u16(data + at + 30);
    size_t comment_length = read_u16(data + at + 32);
    size_t header_length = CENTRAL_HEADER_SIZE + name_length + extra_length + comment_length;
    if (bytes.length - at < header_length) {
        error_set(error, "damaged zip archive: central directory");
        return false;
    }

    *entry = (DocsZipEntry){
        .name = { (const char *)data + at + CENTRAL_HEADER_SIZE, name_length },
        .method = read_u16(data + at + 10),
        .crc32 = read_u32(data + at + 16),
        .compressed_size = read_u32(data + at + 20),
        .size = read_u32(data + at + 24),
        .header_offset = read_u32(data + at + 42),
    };
    if (entry->compressed_size == UINT32_MAX || entry->size == UINT32_MAX
        || entry->header_offset == UINT32_MAX) {
        error_set(error, "zip64 archives are not supported");
        return false;
    }
    if (read_u16(data + at + 8) & FLAG_ENCRYPTED) {
        error_set(error, "%.*s: encrypted zip entries are not supported", STR_PRINT(entry->name));
        return false;
    }
    *position = at + header_length;
    return true;
}

bool docs_zip_open(Arena *arena, Str bytes, DocsZip *zip, Error *error) {
    size_t end = 0;
    if (!find_end_record(bytes, &end)) {
        error_set(error, "not a zip archive");
        return false;
    }
    const uint8_t *record = (const uint8_t *)bytes.data + end;
    size_t entry_count = read_u16(record + 10);
    size_t directory_offset = read_u32(record + 16);
    if (entry_count == UINT16_MAX || directory_offset == UINT32_MAX) {
        error_set(error, "zip64 archives are not supported");
        return false;
    }
    if (directory_offset > end) {
        error_set(error, "damaged zip archive: central directory outside the file");
        return false;
    }

    zip->bytes = bytes;
    vec_init(&zip->entries, arena, sizeof(DocsZipEntry));
    size_t position = directory_offset;
    for (size_t i = 0; i < entry_count; i++) {
        DocsZipEntry *entry = vec_push(&zip->entries);
        if (!read_central_header(bytes, &position, entry, error)) {
            return false;
        }
    }
    return true;
}

const DocsZipEntry *docs_zip_find(const DocsZip *zip, Str name) {
    for (size_t i = 0; i < zip->entries.count; i++) {
        const DocsZipEntry *entry = vec_at(&zip->entries, i);
        if (str_equal(entry->name, name)) {
            return entry;
        }
    }
    return nullptr;
}

/* The CRC-32 of zip (and gzip, PNG...): polynomial 0xEDB88320, bits reflected. */
static uint32_t crc32_of(const uint8_t *data, size_t size) {
    uint32_t table[256];
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t value = n;
        for (int bit = 0; bit < 8; bit++) {
            value = (value & 1) ? 0xedb88320 ^ (value >> 1) : value >> 1;
        }
        table[n] = value;
    }

    uint32_t crc = 0xffffffff;
    for (size_t i = 0; i < size; i++) {
        crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    }
    return crc ^ 0xffffffff;
}

/* Where the entry's data starts, after its local header. */
static bool locate_data(const DocsZip *zip, const DocsZipEntry *entry, Str *compressed,
                        Error *error) {
    const uint8_t *data = (const uint8_t *)zip->bytes.data;
    size_t length = zip->bytes.length;
    size_t at = entry->header_offset;
    if (at > length || length - at < LOCAL_HEADER_SIZE || read_u32(data + at) != LOCAL_SIGNATURE) {
        error_set(error, "%.*s: damaged zip entry header", STR_PRINT(entry->name));
        return false;
    }
    size_t start = at + LOCAL_HEADER_SIZE + read_u16(data + at + 26) + read_u16(data + at + 28);
    if (start > length || length - start < entry->compressed_size) {
        error_set(error, "%.*s: zip entry cut short", STR_PRINT(entry->name));
        return false;
    }
    *compressed = (Str){ (const char *)data + start, entry->compressed_size };
    return true;
}

bool docs_zip_read(Arena *arena, const DocsZip *zip, const DocsZipEntry *entry, Str *contents,
                   Error *error) {
    Str compressed;
    if (!locate_data(zip, entry, &compressed, error)) {
        return false;
    }

    uint8_t *output = arena_alloc(arena, entry->size);
    if (entry->method == 0) {
        if (compressed.length != entry->size) {
            error_set(error, "%.*s: damaged stored zip entry", STR_PRINT(entry->name));
            return false;
        }
        memcpy(output, compressed.data, entry->size);
    } else if (entry->method == 8) {
        if (!docs_inflate(compressed, output, entry->size, error)) {
            error_prefix(error, "%.*s", STR_PRINT(entry->name));
            return false;
        }
    } else {
        error_set(error, "%.*s: zip compression method %u is not supported",
                  STR_PRINT(entry->name), entry->method);
        return false;
    }

    if (crc32_of(output, entry->size) != entry->crc32) {
        error_set(error, "%.*s: CRC-32 does not match", STR_PRINT(entry->name));
        return false;
    }
    *contents = (Str){ (const char *)output, entry->size };
    return true;
}
