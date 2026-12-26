/*
 * license/microsoft_store.h — the license of the copy sold on the Microsoft Store (CM7b2).
 *
 * The purchase belongs to the Microsoft account: there is no key, no server of ours and no
 * confirmation to make. Windows keeps the license, decides how long it holds without a
 * connection, and does not even start the program after the trial ends. What is left here is
 * to ask Windows, and to block an asmdbg that was open when the trial ended or that was
 * copied out of its package.
 */
#pragma once

#include "base/arena.h"
#include "base/store_app.h"
#include "license/license.h"

/* What asking Windows gave. */
typedef struct {
    bool is_answered;
    StoreAppLicense license;    /* when it answered */
    Str problem;                /* when it did not */
    bool is_from_store;         /* the package was installed by the Store */
} StoreAnswer;

/* The state at `now` for that answer. Without one, a package installed by the Store works:
   Windows already checked its license to start it. */
LicenseStatus microsoft_store_judge(Arena *arena, const StoreAnswer *answer, int64_t now);

/* Asks Windows and keeps the answer for microsoft_store_status. It takes a second or two: the
   server does it in a thread of its own, every minute. */
void microsoft_store_refresh(int64_t now);

/* The state by the answer kept. Asks Windows when there is none yet, or when the one kept
   blocks the work and is not from this moment: the user may have just bought it. */
LicenseStatus microsoft_store_status(Arena *arena, int64_t now);
