/*
 * license/microsoft_store.c — see microsoft_store.h.
 */
#include "license/microsoft_store.h"

#include "base/error.h"
#include "base/thread.h"

constexpr int64_t BLOCKED_KEEP_SECONDS = 2;

LicenseStatus microsoft_store_judge(Arena *arena, const StoreAnswer *answer, int64_t now) {
    LicenseStatus status = { .problem = answer->problem };
    const StoreAppLicense *license = &answer->license;
    if (!answer->is_answered) {
        status.state = answer->is_from_store ? LICENSE_NOT_CHECKED : LICENSE_REFUSED;
        status.message = answer->is_from_store
                             ? STR_LIT("O Windows não informou a licença agora. O asmdbg continua "
                                       "funcionando.")
                             : STR_LIT("Esta cópia do asmdbg é a da Microsoft Store e só funciona "
                                       "instalada por ela.");
    } else if (license->is_trial && now >= license->expires) {
        status.until = license->expires;
        status.state = LICENSE_TRIAL_ENDED;
        status.message = STR_LIT("A avaliação terminou. Para continuar usando o asmdbg, compre a "
                                 "licença na Microsoft Store.");
    } else if (!license->is_active) {
        /* Measured: for an account with no license, Windows says "trial" until the year 9999. */
        status.state = LICENSE_REFUSED;
        status.message = STR_LIT("A Microsoft Store não encontrou a licença do asmdbg. Entre na "
                                 "Store com a conta que comprou, ou compre a licença.");
    } else if (license->is_trial) {
        license_judge_trial(arena, license->expires, now, &status);
    } else {
        status.state = LICENSE_ACTIVE;
        status.message = STR_LIT("Licença vitalícia da Microsoft Store, ligada à sua conta "
                                 "Microsoft.");
    }
    license_set_permissions(&status);
    return status;
}

/* The last answer of Windows, for every thread of the process. */
static Mutex kept_lock;
static struct {
    bool is_filled;
    bool is_answered;
    bool is_from_store;
    StoreAppLicense license;
    Error problem;
    int64_t asked_at;
} kept;

/* Asks and keeps the answer. */
static void ask_windows(int64_t now, bool is_locked) {
    StoreAppLicense license = { 0 };
    Error problem = { 0 };
    bool is_answered = store_app_license(&license, &problem);
    bool is_from_store = store_app_is_from_store();
    if (!is_locked) {
        mutex_lock(&kept_lock);
    }
    kept.is_filled = true;
    kept.is_answered = is_answered;
    kept.is_from_store = is_from_store;
    kept.license = license;
    kept.problem = problem;
    kept.asked_at = now;
    if (!is_locked) {
        mutex_unlock(&kept_lock);
    }
}

static LicenseStatus judge_kept(Arena *arena, int64_t now) {
    StoreAnswer answer = {
        .is_answered = kept.is_answered,
        .license = kept.license,
        .problem = str_format(arena, "%s", kept.is_answered ? "" : kept.problem.message),
        .is_from_store = kept.is_from_store,
    };
    return microsoft_store_judge(arena, &answer, now);
}

void microsoft_store_refresh(int64_t now) {
    ask_windows(now, false);
}

LicenseStatus microsoft_store_status(Arena *arena, int64_t now) {
    mutex_lock(&kept_lock);
    if (!kept.is_filled) {
        ask_windows(now, true);
    }
    LicenseStatus status = judge_kept(arena, now);
    bool is_recent = now >= kept.asked_at && now < kept.asked_at + BLOCKED_KEEP_SECONDS;
    if (!status.is_allowed && !is_recent) {
        ask_windows(now, true);
        status = judge_kept(arena, now);
    }
    mutex_unlock(&kept_lock);
    return status;
}
