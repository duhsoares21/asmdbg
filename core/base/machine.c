/*
 * base/machine.c — the MachineGuid of the registry and the system's random generator.
 */
#include "base/machine.h"

#include <windows.h>
#include <bcrypt.h>

#include "base/sha256.h"
#include "base/win32.h"

bool machine_identifier(Arena *arena, Str *identifier, Error *error) {
    wchar_t guid[64];
    DWORD size = sizeof guid;
    LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography",
                                  L"MachineGuid", RRF_RT_REG_SZ, nullptr, guid, &size);
    if (status != ERROR_SUCCESS) {
        error_set(error, "nao consegui identificar este computador (MachineGuid, erro %ld)", status);
        return false;
    }
    Sha256 sha;
    if (!sha256_begin(&sha, error)) {
        return false;
    }
    /* The prefix keeps the result different from other programs' hash of the same GUID. */
    Str text = str_format(arena, "asmdbg:%.*s", STR_PRINT(win32_str_from_wide(arena, guid)));
    sha256_update(&sha, text.data, text.length);
    *identifier = sha256_finish(&sha, arena);
    return true;
}

Str machine_random_hex(Arena *arena, size_t byte_count) {
    unsigned char *bytes = arena_alloc(arena, byte_count);
    BCryptGenRandom(nullptr, bytes, (ULONG)byte_count, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    StrBuilder hex;
    str_builder_init(&hex, arena);
    for (size_t i = 0; i < byte_count; i++) {
        str_builder_append_format(&hex, "%02x", bytes[i]);
    }
    return str_builder_result(&hex);
}
