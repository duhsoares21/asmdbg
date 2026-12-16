/*
 * base/sha256.c — SHA-256 through the Windows CNG API (bcrypt.dll).
 */
#include "base/sha256.h"

#include <windows.h>
#include <bcrypt.h>

#include "base/file.h"

constexpr size_t SHA256_DIGEST_SIZE = 32;
constexpr size_t SHA256_READ_SIZE = 1 << 16;

bool sha256_begin(Sha256 *sha, Error *error) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    NTSTATUS status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(status)) {
        error_set(error, "SHA-256 is not available (status 0x%08lx)", (unsigned long)status);
        return false;
    }

    BCRYPT_HASH_HANDLE hash = nullptr;
    status = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
    if (!BCRYPT_SUCCESS(status)) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        error_set(error, "SHA-256 is not available (status 0x%08lx)", (unsigned long)status);
        return false;
    }

    sha->algorithm = algorithm;
    sha->hash = hash;
    return true;
}

void sha256_update(Sha256 *sha, const void *bytes, size_t size) {
    /* BCryptHashData takes a 32-bit length: large inputs go in slices. */
    const unsigned char *next = bytes;
    while (size > 0) {
        ULONG slice = size > 0x40000000 ? 0x40000000 : (ULONG)size;
        BCryptHashData(sha->hash, (PUCHAR)next, slice, 0);
        next += slice;
        size -= slice;
    }
}

Str sha256_finish(Sha256 *sha, Arena *arena) {
    unsigned char digest[SHA256_DIGEST_SIZE];
    BCryptFinishHash(sha->hash, digest, sizeof digest, 0);
    BCryptDestroyHash(sha->hash);
    BCryptCloseAlgorithmProvider(sha->algorithm, 0);

    static const char HEX[] = "0123456789abcdef";
    char *hex = arena_alloc(arena, 2 * SHA256_DIGEST_SIZE);
    for (size_t i = 0; i < SHA256_DIGEST_SIZE; i++) {
        hex[2 * i] = HEX[digest[i] >> 4];
        hex[2 * i + 1] = HEX[digest[i] & 15];
    }
    return (Str){ hex, 2 * SHA256_DIGEST_SIZE };
}

bool sha256_file(Arena *arena, Str path, Str *hex, Error *error) {
    FileHandle file;
    FileProblem problem;
    if (!file_open(path, FILE_OPEN_READ, &file, &problem)) {
        error_set(error, "cannot open %.*s", STR_PRINT(path));
        return false;
    }

    Sha256 sha;
    if (!sha256_begin(&sha, error)) {
        file_close(file);
        return false;
    }

    char *buffer = arena_alloc(arena, SHA256_READ_SIZE);
    size_t bytes_read = 0;
    bool read_ok = true;
    while ((read_ok = file_read(file, buffer, SHA256_READ_SIZE, &bytes_read)) && bytes_read > 0) {
        sha256_update(&sha, buffer, bytes_read);
    }
    file_close(file);
    *hex = sha256_finish(&sha, arena);
    if (!read_ok) {
        error_set(error, "cannot read %.*s", STR_PRINT(path));
        return false;
    }
    return true;
}
