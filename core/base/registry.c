/*
 * base/registry.c — RegGetValueW and RegDeleteTreeW on HKEY_CURRENT_USER. See registry.h.
 */
#include "base/registry.h"

#include <windows.h>

#include <shlobj.h>

#include "base/win32.h"

bool registry_user_string(Arena *arena, Str key, Str name, Str *value) {
    wchar_t *wide_key = win32_wide_from_str(arena, key);
    wchar_t *wide_name = win32_wide_from_str(arena, name);
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, wide_key, wide_name, RRF_RT_REG_SZ, nullptr, nullptr,
                     &size) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t *text = arena_alloc(arena, size + sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, wide_key, wide_name, RRF_RT_REG_SZ, nullptr, text,
                     &size) != ERROR_SUCCESS) {
        return false;
    }
    *value = win32_str_from_wide(arena, text);
    return true;
}

bool registry_user_delete_key(Str key, Error *error) {
    Arena scratch;
    arena_init(&scratch, 1024);
    LSTATUS status = RegDeleteTreeW(HKEY_CURRENT_USER, win32_wide_from_str(&scratch, key));
    arena_free(&scratch);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
        SetLastError((DWORD)status);
        win32_error_from_last(error, "deleting HKCU\\%.*s", STR_PRINT(key));
        return false;
    }
    return true;
}

void registry_notify_associations(void) {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
