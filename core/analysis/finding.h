/*
 * analysis/finding.h — what the analysis reports: a rule broken at a place in the sources.
 *
 * A finding names its rule, the line where it is reported (always in the original sources,
 * never in the `nasm -E` text), a message with the concrete case, and the function it is in.
 * Some rules add more: places related to the problem (the call that compensates, the
 * instruction that defined a value), the chain of calls from the entry point (STK001), the
 * call where the problem started, and the object it is about (a register, an extern, a
 * label), which tells apart two findings of one rule on one line and lets [suppress] name it.
 *
 * Each rule family collects its findings in a FindingList, where the same rule, line and
 * subject is kept once: the first one added wins, as the Python version did with
 * dict.setdefault. The analysis then joins the families' lists and sorts them.
 *
 * Findings and their texts live in the arena of the analysis run.
 */
#pragma once

#include "analysis/catalog.h"
#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str file;                   /* relative to the project root, with '/' */
    int line;                   /* from 1 */
} FindingLocation;

typedef struct {
    const CatalogRule *rule;
    FindingLocation location;
    Str message;
    Str function;               /* empty: not inside a function */
    Vec related;                /* FindingLocation */
    Vec chain;                  /* Str: STK001/STK002, from the entry point to the callee */
    bool has_origin;
    FindingLocation origin;     /* STK001: the call where the misalignment came in */
    Str subject;                /* empty: none */
    Str suppressed;             /* the [suppress] key that caught it; empty: not suppressed */
} Finding;

/* A new finding of the rule `rule_id`, which must exist, with no related places, chain or
   subject yet. It belongs to no list until added to one. */
Finding *finding_new(Arena *arena, const char *rule_id, FindingLocation location, Str message,
                     Str function);

typedef struct {
    Vec items;                  /* Finding *, in the order they were added */
    Map index;                  /* rule, place and subject -> Finding * */
} FindingList;

void finding_list_init(FindingList *list, Arena *arena);

/* Adds `finding` unless the list has one with the same rule, place and subject; returns
   the finding the list keeps. */
Finding *finding_list_add(FindingList *list, Finding *finding);

/* The finding with this rule, place and subject (empty: none), or nullptr. */
Finding *finding_list_find(const FindingList *list, const char *rule_id,
                           FindingLocation location, Str subject);

/* Sorts findings (Finding *) by file, line and rule, keeping the order of the ones that tie,
   as Python's sort does. */
void finding_sort(Vec *findings);
