/*
 * base/app_folder.c — see app_folder.h.
 */
#include "base/app_folder.h"

/* GetCurrentPackageFamilyName exists from Windows 8 on. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <appmodel.h>

#include "base/file.h"
#include "base/process.h"
#include "base/win32.h"

/* The family name of the package asmdbg runs from; empty when it is not packaged. */
static Str package_family(Arena *arena) {
    constexpr size_t CAPACITY = 128;       /* a family name has at most 64 characters */
    wchar_t name[CAPACITY];
    UINT32 length = CAPACITY;
    if (GetCurrentPackageFamilyName(&length, name) != ERROR_SUCCESS) {
        return (Str){ 0 };
    }
    return win32_str_from_wide(arena, name);
}

Str app_folder_in(Arena *arena, Str local, Str package_family) {
    if (package_family.length > 0) {
        local = str_format(arena, "%.*s\\Packages\\%.*s\\LocalCache\\Local", STR_PRINT(local),
                           STR_PRINT(package_family));
    }
    return file_join(arena, local, STR_LIT("asmdbg"));
}

Str app_folder(Arena *arena) {
    Str local;
    if (!process_environment_variable(arena, STR_LIT("LOCALAPPDATA"), &local) || local.length == 0) {
        Str home = STR_LIT("");
        (void)process_environment_variable(arena, STR_LIT("USERPROFILE"), &home);
        local = file_join(arena, home, STR_LIT("AppData\\Local"));
    }
    return app_folder_in(arena, file_full_path(arena, local), package_family(arena));
}
