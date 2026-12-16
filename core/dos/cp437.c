/*
 * dos/cp437.c — the table of 80h-FFh and the conversions.
 */
#include "dos/cp437.h"

static const uint16_t upper_half[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,     /* 80h */
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,     /* 90h */
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,     /* A0h */
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,     /* B0h */
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,     /* C0h */
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,     /* D0h */
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,     /* E0h */
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,     /* F0h */
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

uint32_t dos_cp437_to_unicode(uint8_t byte) {
    return byte < 0x80 ? byte : upper_half[byte - 0x80];
}

uint8_t dos_cp437_from_unicode(uint32_t code_point) {
    if (code_point < 0x80) {
        return (uint8_t)code_point;
    }
    for (int i = 0; i < 128; i++) {
        if (upper_half[i] == code_point) {
            return (uint8_t)(0x80 + i);
        }
    }
    return '?';
}

bool dos_cp437_is_space(uint8_t byte) {
    return (byte >= 0x09 && byte <= 0x0D) || (byte >= 0x1C && byte <= 0x20) || byte == 0xFF;
}

void dos_cp437_append_utf8(StrBuilder *builder, uint8_t byte) {
    str_builder_append_utf8(builder, dos_cp437_to_unicode(byte));
}

int dos_cp437_to_utf8(uint8_t byte, char utf8[3]) {
    uint32_t code_point = dos_cp437_to_unicode(byte);
    if (code_point < 0x80) {
        utf8[0] = (char)code_point;
        return 1;
    }
    if (code_point < 0x800) {
        utf8[0] = (char)(0xC0 | code_point >> 6);
        utf8[1] = (char)(0x80 | (code_point & 0x3F));
        return 2;
    }
    utf8[0] = (char)(0xE0 | code_point >> 12);
    utf8[1] = (char)(0x80 | ((code_point >> 6) & 0x3F));
    utf8[2] = (char)(0x80 | (code_point & 0x3F));
    return 3;
}

Str dos_cp437_decode(Arena *arena, Str bytes) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < bytes.length; i++) {
        dos_cp437_append_utf8(&text, (uint8_t)bytes.data[i]);
    }
    return str_builder_result(&text);
}

/* Decodes the UTF-8 sequence at text[*at] and moves past it. A malformed sequence (a stray
   continuation byte, a cut-off or overlong sequence, a surrogate) yields -1 and skips one
   byte. */
static int32_t next_code_point(Str text, size_t *at) {
    const unsigned char *bytes = (const unsigned char *)text.data;
    unsigned char lead = bytes[*at];
    *at += 1;
    if (lead < 0x80) {
        return lead;
    }

    int continuation_count;
    int32_t code_point;
    int32_t smallest;
    if ((lead & 0xE0) == 0xC0) {
        continuation_count = 1;
        code_point = lead & 0x1F;
        smallest = 0x80;
    } else if ((lead & 0xF0) == 0xE0) {
        continuation_count = 2;
        code_point = lead & 0x0F;
        smallest = 0x800;
    } else if ((lead & 0xF8) == 0xF0) {
        continuation_count = 3;
        code_point = lead & 0x07;
        smallest = 0x10000;
    } else {
        return -1;
    }

    size_t position = *at;
    for (int i = 0; i < continuation_count; i++) {
        if (position >= text.length || (bytes[position] & 0xC0) != 0x80) {
            return -1;
        }
        code_point = code_point << 6 | (bytes[position] & 0x3F);
        position += 1;
    }
    bool is_surrogate = code_point >= 0xD800 && code_point <= 0xDFFF;
    if (code_point < smallest || code_point > 0x10FFFF || is_surrogate) {
        return -1;
    }
    *at = position;
    return code_point;
}

Str dos_cp437_from_utf8(Arena *arena, Str text) {
    StrBuilder builder;
    str_builder_init(&builder, arena);
    size_t at = 0;
    while (at < text.length) {
        int32_t code_point = next_code_point(text, &at);
        uint8_t byte = code_point < 0 ? '?' : dos_cp437_from_unicode((uint32_t)code_point);
        str_builder_append_char(&builder, (char)byte);
    }
    return str_builder_result(&builder);
}
