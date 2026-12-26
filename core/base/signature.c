/*
 * base/signature.c — ECDSA P-256 verification through the Windows CNG API (bcrypt.dll).
 */
#include "base/signature.h"

#include <string.h>

/* BCryptHash and the algorithm pseudo-handles exist from Windows 10 on. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <bcrypt.h>

constexpr size_t DIGEST_SIZE = 32;

typedef struct {
    BCRYPT_ECCKEY_BLOB header;
    unsigned char point[SIGNATURE_KEY_SIZE];
} PublicKeyBlob;

static_assert(sizeof(PublicKeyBlob) == sizeof(BCRYPT_ECCKEY_BLOB) + SIGNATURE_KEY_SIZE);

bool signature_is_valid(Str public_key, Str message, Str signature) {
    if (public_key.length != SIGNATURE_KEY_SIZE || signature.length != SIGNATURE_SIZE) {
        return false;
    }
    unsigned char digest[DIGEST_SIZE];
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)message.data,
                                   (ULONG)message.length, digest, sizeof digest))) {
        return false;
    }

    PublicKeyBlob blob = {
        .header = { .dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC, .cbKey = SIGNATURE_KEY_SIZE / 2 },
    };
    memcpy(blob.point, public_key.data, SIGNATURE_KEY_SIZE);
    BCRYPT_KEY_HANDLE key = nullptr;
    if (!BCRYPT_SUCCESS(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr,
                                            BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)&blob, sizeof blob,
                                            0))) {
        return false;
    }
    NTSTATUS status = BCryptVerifySignature(key, nullptr, digest, sizeof digest,
                                            (PUCHAR)signature.data, (ULONG)signature.length, 0);
    BCryptDestroyKey(key);
    return BCRYPT_SUCCESS(status);
}
