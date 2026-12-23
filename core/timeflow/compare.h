/*
 * timeflow/compare.h — two stretches of one recording side by side (A and B, e.g. two
 * passes through the same function): what both executed, lined up block by block, what only
 * one of them executed, and the variables that held different values at the same point and
 * can do harm there.
 *
 * Steps: each stretch becomes the list of project blocks it executed. A run (a straight
 * piece as executed) is cut into blocks after every conditional jump that was not taken and
 * before every address where any run of either stretch starts, so the same code gives the
 * same blocks in both: a loop body that one stretch ran after a branch not taken, or an
 * interrupt in the middle of a block in only one of them, do not make two different blocks
 * of the same code. Blocks outside the project (no source line: BIOS, DOS, handlers) are left
 * out. The steps of A and B are lined up by their first address (timeflow/align.h).
 *
 * Divergences: at every column where both executed the same block, each variable the static
 * facts (timeflow/tflow.h) say that block reads is compared, A against B, at the reading
 * instruction. A difference is reported only when it can do harm (user rule: no real
 * divergence, no finding; a difference alone is not one):
 *
 *     - the function that reads it also uses it as an index, an address or the condition of
 *       a jump (TF_FACT_HARM), and
 *     - in A or in B the value came from before the stretch: nothing wrote the variable
 *       inside that stretch before the read (one path set it, the other inherited it)
 *
 * An instruction that reads and writes the variable (inc [x]) is not a place to compare: it
 * only carries the value on, and the reads after it judge what it left (written inside the
 * stretch). Each variable is reported once, at its first such column; the others that differed are
 * kept as differences without risk (`hidden`), so the window can still show them.
 *
 * What a divergence leads to, in the function that read it: the code only one stretch ran
 * after it (`only`), and the first write whose address the variable gave (an index or a
 * pointer fact at an instruction both ran) that went to different addresses (`moved`).
 *
 * Values are rebuilt by walking the journal once from its oldest record with two memory
 * images (one per stretch), so a comparison costs one pass over the recording.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/vec.h"
#include "timeflow/align.h"
#include "timeflow/recording.h"
#include "timeflow/replay.h"
#include "timeflow/tflow.h"

/* An instruction of a run: its address and whether a block ends after it (a conditional
   jump not taken). */
typedef struct {
    uint64_t address;
    bool ends_block;
} TfInstruction;

/* The instructions of a run, in order, into `instructions` (TfInstruction, from `arena`).
   Only the machine knows (it decodes), as TfIndexInRun. */
typedef void (*TfRunDecode)(void *context, const TfRun *run, Arena *arena, Vec *instructions);

typedef struct {
    TfIndexInRun index_in_run;
    TfRunDecode decode;
    void *context;
} TfMachine;

constexpr size_t TF_COMPARE_MAX_RUNS = 500000;   /* runs read per stretch */
constexpr size_t TF_COMPARE_VALUE_MAX = 64;      /* bytes compared per variable */
constexpr uint8_t TF_FACT_HARM = TF_FACT_INDEX | TF_FACT_POINTER | TF_FACT_CONDITION;

enum { TF_SIDE_A = 0, TF_SIDE_B = 1 };

typedef struct {
    uint64_t from;
    uint64_t to;                /* tick after the stretch */
} TfSpan;

/* A project block as one stretch executed it. */
typedef struct {
    uint64_t tick;              /* of its first instruction */
    uint64_t end;               /* tick after its last instruction */
    uint64_t start;             /* address of the first instruction */
    uint64_t last;              /* address of the last one */
    uint32_t segment;
    size_t run;                 /* the run it is part of, in TfSide.runs */
} TfStep;

typedef struct {
    TfSpan span;
    Vec runs;                   /* TfRun */
    Vec steps;                  /* TfStep */
    size_t *column_of;          /* the column of each step */
    bool is_truncated;          /* more than TF_COMPARE_MAX_RUNS runs: the rest is left out */
    uint64_t aligned_to;        /* tick after the last run read (span.to unless truncated) */
} TfSide;

/* Consecutive columns where only one stretch executed something. */
typedef struct {
    int side;                   /* TF_SIDE_A or TF_SIDE_B: the one that executed it */
    size_t first_column;
    size_t column_count;
    uint64_t from;              /* tick of its first step */
    uint64_t to;                /* tick after its last step */
    uint64_t start;             /* address of its first step */
    uint64_t last;              /* last address of its last step */
} TfOnly;

/* A write that went somewhere else: the same instruction, at the same point of A and B, with
   its address taken from the divergent variable (an index or a pointer the facts name),
   wrote to different addresses (e.g. the right element in A, another one in B). */
typedef struct {
    bool is_found;
    uint64_t at;                /* the writing instruction */
    size_t column;
    TfWrite write[2];           /* in A and in B */
} TfMovedWrite;

typedef struct {
    const TfSymbol *symbol;
    size_t size;                /* bytes compared */
    uint64_t at;                /* the instruction that reads it */
    size_t column;
    uint64_t tick[2];           /* of that instruction, in A and in B */
    uint8_t value[2][TF_COMPARE_VALUE_MAX];
    bool written[2];            /* written inside the stretch before that tick */
    uint8_t uses;               /* TF_FACT_INDEX/POINTER/CONDITION/LOOP in the function */
    int64_t only;               /* the TfOnly that follows in the same function, or -1 */
    TfMovedWrite moved;         /* the first write it sent elsewhere, in the same function */
} TfDivergence;

typedef struct {
    Arena arena;
    bool is_built;
    /* the state of the recording it was built for */
    const TfRecording *recording;
    uint64_t first;
    uint64_t end;
    uint64_t now_tick;
    TfSide side[2];
    Vec columns;                /* TfAlignColumn: indexes of steps of A and B */
    Vec only;                   /* TfOnly, in column order */
    Vec divergences;            /* TfDivergence that can do harm, in column order */
    Vec hidden;                 /* TfDivergence: the other variables that differed */
} TfCompare;

/* Compares the stretches `a` and `b` of `recording` (a comparison built before is freed
   first). `info` gives the project lines, symbols and facts. */
void tf_compare_build(TfCompare *compare, const TfRecording *recording, const TfInfo *info,
                      const TfMachine *machine, TfSpan a, TfSpan b);

/* The same, reading at most `max_runs` runs per stretch (0 = TF_COMPARE_MAX_RUNS). */
void tf_compare_build_with(TfCompare *compare, const TfRecording *recording, const TfInfo *info,
                           const TfMachine *machine, TfSpan a, TfSpan b, size_t max_runs);
void tf_compare_free(TfCompare *compare);

/* Whether the comparison was built for `recording` in its present state. */
bool tf_compare_is_current(const TfCompare *compare, const TfRecording *recording);

/* The step of `side` that executes `tick` (or the last one starting before it). */
bool tf_compare_step_at(const TfCompare *compare, int side, uint64_t tick, size_t *step);

/* The tick of the other stretch lined up with `tick` of `side`: the same instruction of the
   same block when both executed it; where only `side` executed, the end of the last block
   both executed before (the other stretch stays there). */
uint64_t tf_compare_other_tick(const TfCompare *compare, int side, uint64_t tick);

/* The function an address belongs to: the nearest symbol at or before it whose name has no
   '.', up to the next such symbol. False when there is none. */
bool tf_info_function_at(const TfInfo *info, uint64_t address, const TfSymbol **function,
                         uint64_t *end);
