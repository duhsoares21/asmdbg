/*
 * license/token.c — see token.h.
 */
#include "license/token.h"

#include "base/json.h"
#include "base/signature.h"
#include "base/value.h"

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

static Str text_member(const Value *object, const char *name) {
    const Value *value = value_object_get(object, str_from_cstr(name));
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

static int64_t integer_member(const Value *object, const char *name) {
    const Value *value = value_object_get(object, str_from_cstr(name));
    return value != nullptr && value->kind == VALUE_INTEGER ? value->integer : 0;
}

/* What the kind cannot do without: a server mistake must not become a license with no end. */
static bool is_complete(const LicenseToken *token) {
    if (token->machine.length == 0 || token->issued <= 0) {
        return false;
    }
    return token->kind == LICENSE_TOKEN_TRIAL ? token->expires > 0 : token->key.length > 0;
}

bool license_token_read(Arena *arena, Str text, Str public_key, LicenseToken *token, Error *error) {
    size_t dot = 0;
    Str signature;
    Str payload;
    if (!str_find(text, STR_LIT("."), &dot)
        || !decode_base64url(arena, str_slice(text, dot + 1, text.length), &signature)
        || !decode_base64url(arena, str_slice(text, 0, dot), &payload)
        || !signature_is_valid(public_key, str_slice(text, 0, dot), signature)) {
        error_set(error, "a licença não foi assinada pelo servidor do asmdbg");
        return false;
    }

    Value *object;
    if (!json_parse(arena, payload, &object, error)) {
        error_prefix(error, "licença ilegível");
        return false;
    }
    Str kind = object->kind == VALUE_OBJECT ? text_member(object, "kind") : (Str){ 0 };
    bool is_trial = str_equal(kind, STR_LIT("trial"));
    const Value *check_by = object->kind == VALUE_OBJECT
                                ? value_object_get(object, STR_LIT("check_by")) : nullptr;
    /* check_by null is what makes a license permanent: absent is a mistake, not a gift. */
    if (!(is_trial || (str_equal(kind, STR_LIT("license")) && check_by != nullptr))
        || !str_equal(text_member(object, "product"), STR_LIT("asmdbg"))) {
        error_set(error, "esta licença não é de um formato que esta versão conhece");
        return false;
    }
    *token = (LicenseToken){
        .kind = is_trial ? LICENSE_TOKEN_TRIAL : LICENSE_TOKEN_LICENSE,
        .machine = text_member(object, "machine"),
        .nonce = text_member(object, "nonce"),
        .key = text_member(object, "key"),
        .major = integer_member(object, "major"),
        .issued = integer_member(object, "issued"),
        .check_by = integer_member(object, "check_by"),
        .expires = integer_member(object, "expires"),
    };
    bool is_check_valid = is_trial || check_by->kind == VALUE_NULL || token->check_by > 0;
    if (!is_complete(token) || !is_check_valid) {
        error_set(error, "a licença veio incompleta do servidor");
        return false;
    }
    return true;
}
