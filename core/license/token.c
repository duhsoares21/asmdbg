/*
 * license/token.c — see token.h.
 */
#include "license/token.h"

#include "base/json.h"
#include "base/signed_text.h"
#include "base/value.h"

/* What the kind cannot do without: a server mistake must not become a license with no end. */
static bool is_complete(const LicenseToken *token) {
    if (token->machine.length == 0 || token->issued <= 0) {
        return false;
    }
    return token->kind == LICENSE_TOKEN_TRIAL ? token->expires > 0 : token->key.length > 0;
}

bool license_token_read(Arena *arena, Str text, Str public_key, LicenseToken *token, Error *error) {
    Str payload;
    if (!signed_text_read(arena, text, public_key, &payload)) {
        error_set(error, "a licença não foi assinada pelo servidor do asmdbg");
        return false;
    }

    Value *object;
    if (!json_parse(arena, payload, &object, error)) {
        error_prefix(error, "licença ilegível");
        return false;
    }
    Str kind = value_object_text(object, STR_LIT("kind"));
    bool is_trial = str_equal(kind, STR_LIT("trial"));
    const Value *check_by = object->kind == VALUE_OBJECT
                                ? value_object_get(object, STR_LIT("check_by")) : nullptr;
    /* check_by null is what makes a license permanent: absent is a mistake, not a gift. */
    if (!(is_trial || (str_equal(kind, STR_LIT("license")) && check_by != nullptr))
        || !str_equal(value_object_text(object, STR_LIT("product")), STR_LIT("asmdbg"))) {
        error_set(error, "esta licença não é de um formato que esta versão conhece");
        return false;
    }
    *token = (LicenseToken){
        .kind = is_trial ? LICENSE_TOKEN_TRIAL : LICENSE_TOKEN_LICENSE,
        .machine = value_object_text(object, STR_LIT("machine")),
        .nonce = value_object_text(object, STR_LIT("nonce")),
        .key = value_object_text(object, STR_LIT("key")),
        .major = value_object_integer(object, STR_LIT("major")),
        .issued = value_object_integer(object, STR_LIT("issued")),
        .check_by = value_object_integer(object, STR_LIT("check_by")),
        .expires = value_object_integer(object, STR_LIT("expires")),
    };
    bool is_check_valid = is_trial || check_by->kind == VALUE_NULL || token->check_by > 0;
    if (!is_complete(token) || !is_check_valid) {
        error_set(error, "a licença veio incompleta do servidor");
        return false;
    }
    return true;
}
