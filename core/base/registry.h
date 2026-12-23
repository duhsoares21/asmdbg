/*
 * base/registry.h — the current user's part of the Windows registry (HKEY_CURRENT_USER).
 *
 * A per-user installation registers itself there (the "Apps" list of Windows reads
 * Software\Microsoft\Windows\CurrentVersion\Uninstall\<name>); the uninstaller reads where
 * that entry says the program is and removes the entry. Keys are written with backslashes.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* The text value `name` of the key, copied into `arena`; false when the key or the value
   does not exist or is not text. */
bool registry_user_string(Arena *arena, Str key, Str name, Str *value);

/* Deletes the key with everything under it. A key that does not exist is fine. */
[[nodiscard]] bool registry_user_delete_key(Str key, Error *error);

/* Tells the Explorer that file associations changed (after adding or removing one). */
void registry_notify_associations(void);
