/*
 * tests/test_microsoft_store.c — the state for each answer of the Store
 * (license/microsoft_store.h). This test has no package, so Windows itself refuses to answer.
 */
#include "license/microsoft_store.h"

#include "tests/check.h"

constexpr int64_t NOW = 1800000000;
constexpr int64_t DAY = 24 * 60 * 60;

static LicenseStatus judge(Arena *arena, bool is_active, bool is_trial, int64_t expires) {
    StoreAnswer answer = {
        .is_answered = true,
        .license = { .is_active = is_active, .is_trial = is_trial, .expires = expires },
    };
    return microsoft_store_judge(arena, &answer, NOW);
}

int main(void) {
    Arena arena;
    arena_init(&arena, 4096);

    LicenseStatus status = judge(&arena, true, false, 0);
    CHECK(status.state == LICENSE_ACTIVE && status.is_allowed && status.is_editing_allowed);
    CHECK(status.until == 0);

    status = judge(&arena, true, true, NOW + 2 * DAY);
    CHECK(status.state == LICENSE_TRIAL && status.is_allowed && status.until == NOW + 2 * DAY);
    CHECK(str_find(status.message, STR_LIT("faltam 2 dias"), &(size_t){ 0 }));

    /* the trial ended with asmdbg open, whatever Windows still says */
    status = judge(&arena, true, true, NOW);
    CHECK(status.state == LICENSE_TRIAL_ENDED && !status.is_allowed && !status.is_editing_allowed);

    /* never bought, refunded, or another account: with no license Windows says "trial" until
       the year 9999 */
    status = judge(&arena, false, true, 253402214400);
    CHECK(status.state == LICENSE_REFUSED && !status.is_allowed && !status.is_editing_allowed);
    status = judge(&arena, false, false, 0);
    CHECK(status.state == LICENSE_REFUSED && !status.is_allowed && !status.is_editing_allowed);

    /* no answer: only who came from the Store goes on */
    StoreAnswer none = { .problem = STR_LIT("x"), .is_from_store = true };
    status = microsoft_store_judge(&arena, &none, NOW);
    CHECK(status.state == LICENSE_NOT_CHECKED && status.is_allowed);
    CHECK_STR(status.problem, STR_LIT("x"));
    none.is_from_store = false;
    status = microsoft_store_judge(&arena, &none, NOW);
    CHECK(status.state == LICENSE_REFUSED && !status.is_allowed);

    status = microsoft_store_status(&arena, NOW);
    CHECK(status.state == LICENSE_REFUSED && status.problem.length > 0);
    arena_free(&arena);
    return check_exit_code();
}
