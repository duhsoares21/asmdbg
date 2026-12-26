/*
 * server/licensing.c — see licensing.h.
 */
#include "server/licensing.h"

#include "base/clock.h"
#include "base/thread.h"
#include "license/license.h"

constexpr double LOOK_EVERY_SECONDS = 60.0;     /* license_refresh decides when to really ask */

static Value *current_status(Arena *arena) {
    LicenseContext context;
    if (license_context(arena, &context)) {
        LicenseStatus status = license_status(arena, &context);
        return license_status_value(arena, &context, &status);
    }
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("required"), value_new_bool(arena, false));
    value_object_set(object, STR_LIT("allowed"), value_new_bool(arena, true));
    return object;
}

bool licensing_status([[maybe_unused]] Server *server, Arena *arena,
                      [[maybe_unused]] const Value *args, Value **result,
                      [[maybe_unused]] Error *error) {
    *result = current_status(arena);
    return true;
}

bool licensing_allows(Arena *arena, Error *error) {
    LicenseContext context;
    if (!license_context(arena, &context)) {
        return true;
    }
    LicenseStatus status = license_status(arena, &context);
    if (!status.is_allowed) {
        error_set(error, "%.*s", STR_PRINT(status.message));
    }
    return status.is_allowed;
}

/* The part of the state the UI shows differently. */
typedef struct {
    LicenseState state;
    int64_t until;
    bool is_known;
} Shown;

static void watch_license(void *argument) {
    Server *server = argument;
    Shown shown = { 0 };
    for (;;) {
        Arena arena;
        arena_init(&arena, 64 * 1024);
        LicenseContext context;
        (void)license_context(&arena, &context);
        Error error;
        (void)license_refresh(&arena, &context, false, &error);     /* kept in the state */
        LicenseStatus status = license_status(&arena, &context);
        if (!shown.is_known || shown.state != status.state || shown.until != status.until) {
            shown = (Shown){ status.state, status.until, true };
            Value *event = license_status_value(&arena, &context, &status);
            value_object_set(event, STR_LIT("event"), value_new_string(&arena, STR_LIT("license")));
            server_send(server, event);
        }
        arena_free(&arena);
        clock_sleep(LOOK_EVERY_SECONDS);
    }
}

void licensing_start(Server *server) {
    Arena arena;
    arena_init(&arena, 1024);
    LicenseContext context;
    bool is_required = license_context(&arena, &context);
    arena_free(&arena);
    if (is_required) {
        static Thread thread;
        thread_start(&thread, watch_license, server);
    }
}
