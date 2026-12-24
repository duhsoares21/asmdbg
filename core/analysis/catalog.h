/*
 * analysis/catalog.h — the rules the analysis can report: id, title, severity, how to fix.
 *
 * This table is the source of truth for every rule. The full specification of each one
 * (what it detects, where it reports, what it leaves out on purpose) is in docs/REGRAS.md,
 * and tests/test_docs_sync.py keeps the documents, the user guide and the test corpus in
 * step with the Python catalog; tests/test_core_analysis.py keeps this table equal to it,
 * except for the rules that only this version has (CC*, phase C10a; LOOP001, phase FX5b).
 *
 * Titles and hints are shown to the user, so they are in Portuguese, like every message of
 * a finding.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/str.h"

typedef enum : uint8_t {
    CATALOG_ERROR,
    CATALOG_WARNING,
} CatalogSeverity;

typedef struct {
    const char *id;             /* STK001, HYG004... */
    CatalogSeverity severity;
    const char *phase;          /* the development phase that created the rule */
    const char *title;
    const char *hint;           /* how to fix it in general; a finding's message has the case */
} CatalogRule;

/* The rule called `id`, or nullptr when there is none. */
const CatalogRule *catalog_find(Str id);

/* The rules in catalog order (the order of docs/REGRAS.md), for listings. */
size_t catalog_count(void);
const CatalogRule *catalog_rule(size_t index);

/* "error" or "warning", as reports and the protocol write it. */
Str catalog_severity_name(CatalogSeverity severity);
