/*
 * update/update.h — new versions of the asmdbg sold on the site.
 *
 * The owner publishes, for each major version, one short text at SERVER/updates/MAJOR.txt: what
 * the newest version is, where its installer is, and the installer's SHA-256
 * (docs/licenca/ATUALIZACAO.md). It is signed (base/signed_text) with a key that is not on any
 * server, so whoever takes over the site still cannot make asmdbg run another program. The
 * license is not involved: whoever may use a major version gets all its updates.
 *
 * Nothing is installed without the user: update_check only finds out, and the UI asks. Then
 * update_download brings the installer and update_install starts it. The installer waits for
 * asmdbg to close, replaces the program's folder and opens it again (ui/AsmdbgSetup).
 *
 * Only the program that is sold does this. A build of the source has no address to ask, and
 * the Microsoft Store updates its own copy: update_context returns false for both.
 *
 * What was found stays in update\\update.json, in asmdbg's folder, next to the installer.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/http.h"
#include "base/str.h"
#include "base/value.h"

typedef struct {
    Str server;                 /* base URL, without a final slash */
    Str public_key;             /* base/signature's 64 bytes */
    Str folder;                 /* where update.json and the installer are */
    Str version;                /* of this asmdbg: "1.0.3" */
    int64_t now;                /* the computer's time at the question */
} UpdateContext;

/* Where this build looks for updates; false when it does not. Strings in `arena`. */
bool update_context(Arena *arena, UpdateContext *context);

typedef struct {
    bool is_available;          /* there is a version newer than this one; the next four say which */
    Str version;
    Str notes;                  /* what changed, for the user; may be empty */
    int64_t size;               /* of the installer, in bytes */
    bool is_downloaded;
    int64_t checked;            /* the last time the question was answered; 0: never */
    Str problem;                /* why the last question failed; empty: it did not */
} UpdateStatus;

/* What is known now, without the network. Strings in `arena`. */
UpdateStatus update_status(Arena *arena, const UpdateContext *context);

/* Asks what the newest version is. Without `is_forced`, only once a day, or an hour after a
   question that failed. Fails when the question was asked and not answered. */
[[nodiscard]] bool update_check(Arena *arena, const UpdateContext *context, bool is_forced,
                                Error *error);

/* Downloads the installer of the version found and checks it against the signed SHA-256; one
   already there and intact is kept. `progress` may be nullptr. */
[[nodiscard]] bool update_download(Arena *arena, const UpdateContext *context,
                                   HttpProgress *progress, void *progress_context, Error *error);

/* Checks the downloaded installer again and starts it for the folder this asmdbg is in. It
   waits for asmdbg to close, so the caller should end soon. */
[[nodiscard]] bool update_install(Arena *arena, const UpdateContext *context, Error *error);

/* The status as the object the UI reads: {"channel": true, "current", "available", "version",
   "notes", "size", "downloaded", "checked", "problem"}. */
Value *update_status_value(Arena *arena, const UpdateContext *context, const UpdateStatus *status);
