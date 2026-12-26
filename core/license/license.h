/*
 * license/license.h — whether this copy of asmdbg may compile, debug, analyse and record.
 *
 * Only the program that is sold asks: a build of the public source has no channel
 * (CMakeLists.txt, ASMDBG_LICENSE_SERVER and ASMDBG_STORE_ID), license_context returns false
 * and nothing here runs. The copy of the Microsoft Store only asks Windows
 * (license/microsoft_store); all that follows is about the one sold on the site.
 *
 * What was bought does not end. A license covers its major version for life; the date in it
 * (check_by) is only when the purchase must have been confirmed online again, against copied
 * keys. While there is a connection the confirmation is renewed every day, so the user never
 * sees it. Without one for a month, asmdbg asks for a connection, and says that and not
 * "expired". A license with no date is never confirmed again (docs/licenca/API.md says when
 * the server gives one).
 *
 * The first opening starts the trial by itself. With no connection then, asmdbg works for
 * three days and asks for one after that. When the trial ends, asmdbg does not open any more;
 * only who bought it, and is just missing the confirmation, still opens and edits files.
 *
 * The state is a file, license\\license.json in asmdbg's folder: the server's signed answer
 * plus what asmdbg noted. The UI's server, TimeFlow's and the command line share it, so it is
 * replaced in one step, and an answer that arrives after another process changed the license
 * is dropped.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/value.h"
#include "license/token.h"

typedef struct {
    Str store_id;               /* the Store's product; empty: the program sold on the site */
    Str server;                 /* base URL, without a final slash */
    Str public_key;             /* base/signature's 64 bytes */
    Str folder;                 /* where license.json is */
    int major;                  /* of this asmdbg */
    int64_t now;                /* the computer's time at the question */
} LicenseContext;

/* What this build checks licenses with; false when it checks none. Strings in `arena`. */
bool license_context(Arena *arena, LicenseContext *context);

typedef enum : uint8_t {
    /* everything works */
    LICENSE_ACTIVE,
    LICENSE_TRIAL,
    LICENSE_NOT_CHECKED,        /* never reached the server; the first three days */
    /* only opening and editing */
    LICENSE_CHECK_NEEDED,       /* bought, but not confirmed for a month */
    /* nothing but the license window */
    LICENSE_TRIAL_ENDED,
    LICENSE_FIRST_CHECK_NEEDED, /* the three days passed with no connection */
    LICENSE_OTHER_MAJOR,        /* bought for an earlier major version */
    LICENSE_REFUSED,            /* the server no longer accepts the key here */
} LicenseState;

typedef struct {
    LicenseState state;
    bool is_allowed;            /* compiling, debugging, analysing and recording */
    bool is_editing_allowed;    /* opening and editing files */
    Str key;                    /* the license's, or the one waiting for a connection */
    bool is_key_waiting;
    int64_t until;              /* the date the state goes to; 0: none */
    int64_t major;              /* LICENSE_ACTIVE and LICENSE_OTHER_MAJOR */
    Str message;                /* for the user */
    Str problem;                /* why the last question to the server failed; empty: it did not */
} LicenseStatus;

/* Fills the permissions from the state. */
void license_set_permissions(LicenseStatus *status);

/* The state, date and message of a trial that ends at `expires`. */
void license_judge_trial(Arena *arena, int64_t expires, int64_t now, LicenseStatus *status);

/* The state now, without the network. Strings in `arena`. */
LicenseStatus license_status(Arena *arena, const LicenseContext *context);

/* Asks the server what is pending: the trial of the first opening, a key typed with no
   connection, the daily confirmation. Without `is_forced`, does nothing when none is due or
   the last attempt was too recent. Fails when a question was asked and not answered with a
   license; license_status still holds then. */
[[nodiscard]] bool license_refresh(Arena *arena, const LicenseContext *context, bool is_forced,
                                   Error *error);

/* Turns the key into this computer's license. With no connection the key is kept and
   license_refresh tries again: that fails here too, saying so. */
[[nodiscard]] bool license_activate(Arena *arena, const LicenseContext *context, Str key,
                                    Error *error);

/* Gives up this computer's place, to use the key on another one. Needs a connection. */
[[nodiscard]] bool license_deactivate(Arena *arena, const LicenseContext *context, Error *error);

/* Takes the license from a file the server's owner sent. */
[[nodiscard]] bool license_import(Arena *arena, const LicenseContext *context, Str path,
                                  Error *error);

/* The gate of the command line: true when this build or its license allows the work. Reaches
   the server first when that could change a refusal, or on the very first use. */
[[nodiscard]] bool license_require(Arena *arena, Error *error);

/* The state as the object the UI reads: {"required": true, "allowed", "editing", "state",
   "message", "problem", "key" (only its end), "waiting", "until", "major", "store_id" (empty
   for the site)}. */
Value *license_status_value(Arena *arena, const LicenseContext *context,
                            const LicenseStatus *status);
