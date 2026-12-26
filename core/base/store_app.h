/*
 * base/store_app.h — the license the Microsoft Store gave this program.
 *
 * Windows only answers a program that runs from its MSIX package. The answer comes from the
 * Store service of the computer, which keeps it for when there is no connection.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"

typedef struct {
    bool is_active;             /* the account may use the program now */
    bool is_trial;
    int64_t expires;            /* seconds since 1970; the end of a trial */
} StoreAppLicense;

/* Asks Windows (StoreContext.GetAppLicenseAsync); waits for at most ten seconds. */
[[nodiscard]] bool store_app_license(StoreAppLicense *license, Error *error);

/* Whether the package was installed by the Store, and not by hand or from a folder. */
bool store_app_is_from_store(void);
