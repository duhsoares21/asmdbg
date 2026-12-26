/*
 * base/signed_text.c — see signed_text.h.
 */
#include "base/signed_text.h"

#include <stdint.h>

#include "base/signature.h"

static int base64url_digit(char c) {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    return c == '-' ? 62 : c == '_' ? 63 : -1;
}

static bool decode_base64url(Arena *arena, Str text, Str *bytes) {
    char *decoded = arena_alloc(arena, text.length + 1);
    size_t length = 0;
    uint32_t bits = 0;
    int bit_count = 0;
    for (size_t i = 0; i < text.length; i++) {
        int digit = base64url_digit(text.data[i]);
        if (digit < 0) {
            return false;
        }
        bits = bits << 6 | (uint32_t)digit;
        bit_count += 6;
        if (bit_count >= 8) {
            bit_count -= 8;
            decoded[length] = (char)(bits >> bit_count & 0xff);
            length += 1;
        }
    }
    *bytes = (Str){ decoded, length };
    return true;
}

bool signed_text_read(Arena *arena, Str text, Str public_key, Str *payload) {
    size_t dot = 0;
    Str signature;
    return str_find(text, STR_LIT("."), &dot)
           && decode_base64url(arena, str_slice(text, dot + 1, text.length), &signature)
           && decode_base64url(arena, str_slice(text, 0, dot), payload)
           && signature_is_valid(public_key, str_slice(text, 0, dot), signature);
}

Str signed_text_key(Arena *arena, Str hex) {
    char *bytes = arena_alloc(arena, hex.length / 2 + 1);
    for (size_t i = 0; i + 1 < hex.length; i += 2) {
        int value = 0;
        for (size_t j = i; j < i + 2; j++) {
            char c = hex.data[j];
            value = value * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        bytes[i / 2] = (char)value;
    }
    return (Str){ bytes, hex.length / 2 };
}
