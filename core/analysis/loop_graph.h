/*
 * analysis/loop_graph.h — the program as a graph of numbered instructions, with the
 * variables each one reads and writes, for the rule about loop counters kept in memory
 * (analysis/loop_counter.h).
 *
 * A node is an instruction; nodes are numbered in source order (unit, section, position), so
 * a loop is a range of numbers: from its head to the last jump back to it. A variable is a
 * place in memory accessed by name with a fixed offset ([count], [state + 4]).
 *
 * Only variables whose every write is in view are tracked. One is left out when its address
 * is taken (lea, an immediate, a pointer in data, an indexed access), when two accesses of
 * different offsets overlap, when the C sources mention it, and when it is written by code
 * the paths from the entry point do not show: code only reached through a pointer or a
 * callback.
 */
#pragma once

#include <stdint.h>

#include "analysis/effects.h"
#include "analysis/program.h"
#include "base/vec.h"

constexpr uint32_t LOOP_NONE = UINT32_MAX;

/* Values further from zero than this are treated as unknown, so that the arithmetic on them
   cannot overflow. */
constexpr int64_t LOOP_VALUE_LIMIT = (int64_t)1 << 40;

typedef struct {
    size_t unit;
    size_t statement;
    const NasmOperation *instruction;
    const Function *owner;      /* or nullptr */
    Effects effects;
    uint32_t next;              /* the instruction execution goes on to, or LOOP_NONE */
    uint32_t jump;              /* where a jmp or jcc goes, or LOOP_NONE */
    uint32_t call;              /* the first instruction of the project function called */
    bool is_conditional;        /* jcc, loop, jcxz */
    bool returns;               /* ret, or a jmp to a function outside the project */
    bool keeps_flags;
    uint32_t variable;          /* of its memory operand, or LOOP_NONE */
    int access_bits;            /* of that access; 0 when it cannot be told */
    bool reads;
    bool writes;
    bool has_constant;          /* it has an immediate operand with a known value */
    int64_t constant;
} LoopNode;

typedef struct {
    size_t unit;
    Str symbol;
    int64_t offset;
    int bits;                   /* the widest access */
    bool is_tracked;
    bool is_written;
    bool has_initial;           /* its value when the program starts is known */
    int64_t initial;
    int initial_bits;
} LoopVariable;

/* What a call to a function may run: the instructions reached from its first one, calls
   included, as one bit per node. */
typedef struct {
    uint32_t entry;
    const uint64_t *nodes;
    RegSet clobbered;           /* registers some of them write */
} LoopBody;

typedef struct {
    const Program *program;
    LoopNode *nodes;
    uint32_t node_count;
    Vec variables;              /* LoopVariable */
    uint32_t entry;             /* where the program starts, or LOOP_NONE */
    Vec bodies;                 /* LoopBody: of the entry and of every function called */
    uint32_t *body_of;          /* by node: the body that starts there, or LOOP_NONE */
} LoopGraph;

/* Builds the graph in the program's arena. Without an entry point in assembly (main in C, a
   library) `entry` is LOOP_NONE and there are no bodies. */
void loop_graph_init(LoopGraph *graph, const Program *program);

const LoopVariable *loop_graph_variable(const LoopGraph *graph, uint32_t variable);
bool loop_graph_body_has(const LoopBody *body, uint32_t node);
