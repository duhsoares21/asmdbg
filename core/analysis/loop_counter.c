/*
 * analysis/loop_counter.c — finds the loops by structure first, which is cheap and rules out
 * almost every variable, and walks the program's paths only for the ones left.
 */
#include "analysis/loop_counter.h"

#include <string.h>

#include "analysis/loop_graph.h"
#include "analysis/loop_paths.h"
#include "analysis/mnemonics.h"

typedef enum : uint8_t { SUMMARY_MISSING, SUMMARY_IN_PROGRESS, SUMMARY_NO, SUMMARY_YES } Summary;

/* What the program does with the variable under study; cleared for each one. */
typedef struct {
    const LoopGraph *graph;
    Arena *arena;
    const Vec *regions;         /* LoopRegion: every loop */
    uint32_t variable;
    bool *is_test;              /* by node: a conditional jump the variable decides */
    bool *is_update;            /* by node: computes the variable from itself */
    bool is_compared_with_constant;
    Summary *always_resets;     /* by node: the function that starts there */
    bool *is_exposed;           /* by node: scratch of find_exposed */
    Vec work;                   /* uint32_t: scratch of find_exposed */
} Study;

static bool is_inside(const LoopRegion *region, uint32_t node) {
    return node >= region->head && node <= region->end;
}

/* The loops of the program: one for each jump back inside a function. */
static Vec find_regions(Arena *arena, const LoopGraph *graph) {
    Vec regions;
    vec_init(&regions, arena, sizeof(LoopRegion));
    for (uint32_t n = 0; n < graph->node_count; n++) {
        const LoopNode *node = &graph->nodes[n];
        if (node->jump <= n && node->owner != nullptr
            && graph->nodes[node->jump].owner == node->owner) {
            *(LoopRegion *)vec_push(&regions) = (LoopRegion){ node->jump, n };
        }
    }
    return regions;
}

/* ------------------------------------------------------------------ one variable */

/* The registers whose value goes into the result of the instruction (not its addresses). */
static RegSet value_registers(const LoopNode *node) {
    RegSet addresses = 0;
    RegSet values = 0;
    const NasmOperation *instruction = node->instruction;
    for (size_t i = 0; i < instruction->operand_count; i++) {
        const NasmOperand *operand = &instruction->operands[i];
        if (operand->kind == NASM_OPERAND_REGISTER) {
            int family = effects_operand_family(operand);
            values |= family != REG_NONE ? regset_of(family) : 0;
        } else if (operand->kind == NASM_OPERAND_MEMORY
                   && !str_equal(instruction->word, STR_LIT("lea"))) {
            const NasmRegister *parts[] = { operand->memory.base, operand->memory.index };
            for (int p = 0; p < 2; p++) {
                int family = parts[p] != nullptr ? regset_family(parts[p]) : REG_NONE;
                addresses |= family != REG_NONE ? regset_of(family) : 0;
            }
        }
    }
    return node->effects.reads & ~(addresses & ~values);
}

/* Follows the variable through the registers of its functions, in source order, and marks
   the jumps it decides and the instructions that compute it from itself. */
static void study_uses(Study *study, uint32_t variable) {
    const LoopGraph *graph = study->graph;
    study->variable = variable;
    study->is_compared_with_constant = false;
    memset(study->is_test, 0, graph->node_count);
    memset(study->is_update, 0, graph->node_count);
    memset(study->always_resets, 0, graph->node_count * sizeof(Summary));
    RegSet carrying = 0;
    const Function *owner = nullptr;
    for (uint32_t n = 0; n < graph->node_count; n++) {
        const LoopNode *node = &graph->nodes[n];
        if (node->owner != owner) {
            owner = node->owner;
            carrying = 0;
        }
        bool is_named = node->variable == variable;
        if (carrying == 0 && !is_named) {
            continue;
        }
        bool has_value = (is_named && node->reads) || (value_registers(node) & carrying) != 0;
        study->is_update[n] = is_named && node->writes && has_value;
        study->is_compared_with_constant |= has_value && node->has_constant
                                            && str_equal(node->instruction->word, STR_LIT("cmp"));
        if (has_value && !node->keeps_flags && node->next != LOOP_NONE
            && graph->nodes[node->next].is_conditional) {
            study->is_test[node->next] = true;
        }
        for (int i = 0; i < node->effects.write_count; i++) {
            RegSet written = regset_of(node->effects.writes[i]);
            carrying = has_value ? carrying | written : carrying & ~written;
        }
        if (str_equal(node->instruction->word, STR_LIT("call"))) {
            carrying &= ~regset_of(REG_RAX);
        }
    }
}

/* Whether the instruction gives the variable a value that does not depend on the old one. */
static bool is_reset(const Study *study, uint32_t node) {
    return study->graph->nodes[node].variable == study->variable
           && study->graph->nodes[node].writes && !study->is_update[node];
}

/* Whether the function that starts at `entry` resets the variable on every path that
   returns. A function already being asked about (recursion) counts as not resetting. */
static bool always_resets(Study *study, uint32_t entry) {
    if (study->always_resets[entry] != SUMMARY_MISSING) {
        return study->always_resets[entry] == SUMMARY_YES;
    }
    const LoopGraph *graph = study->graph;
    study->always_resets[entry] = SUMMARY_IN_PROGRESS;
    Vec work;                   /* uint32_t */
    vec_init(&work, study->arena, sizeof(uint32_t));
    uint64_t *seen = arena_alloc(study->arena, (graph->node_count / 64 + 1) * sizeof(uint64_t));
    *(uint32_t *)vec_push(&work) = entry;
    bool is_resetting = true;
    for (size_t w = 0; w < work.count && is_resetting; w++) {
        uint32_t n = *(uint32_t *)vec_at(&work, w);
        const LoopNode *node = &graph->nodes[n];
        if (is_reset(study, n) || (node->call != LOOP_NONE && always_resets(study, node->call))) {
            continue;
        }
        is_resetting = !node->returns;
        const uint32_t follow[] = { node->next, node->jump };
        for (int i = 0; i < 2; i++) {
            uint32_t to = follow[i];
            if (to != LOOP_NONE && (seen[to / 64] >> (to % 64) & 1) == 0) {
                seen[to / 64] |= (uint64_t)1 << (to % 64);
                *(uint32_t *)vec_push(&work) = to;
            }
        }
    }
    study->always_resets[entry] = is_resetting ? SUMMARY_YES : SUMMARY_NO;
    return is_resetting;
}

/* Marks in is_exposed the instructions of the function that some path reaches from `start`
   with the variable as it was there. */
static void find_exposed(Study *study, uint32_t start) {
    const LoopGraph *graph = study->graph;
    memset(study->is_exposed, 0, graph->node_count);
    study->work.count = 0;
    study->is_exposed[start] = true;
    *(uint32_t *)vec_push(&study->work) = start;
    for (size_t w = 0; w < study->work.count; w++) {
        uint32_t n = *(uint32_t *)vec_at(&study->work, w);
        const LoopNode *node = &graph->nodes[n];
        if (is_reset(study, n) || (node->call != LOOP_NONE && always_resets(study, node->call))) {
            continue;
        }
        const uint32_t follow[] = { node->next, node->jump };
        for (int i = 0; i < 2; i++) {
            uint32_t to = follow[i];
            if (to != LOOP_NONE && !study->is_exposed[to]
                && graph->nodes[to].owner == graph->nodes[start].owner) {
                study->is_exposed[to] = true;
                *(uint32_t *)vec_push(&study->work) = to;
            }
        }
    }
}

static bool leaves(const LoopRegion *region, const LoopNode *node) {
    return node->returns || (node->next != LOOP_NONE && !is_inside(region, node->next))
           || (node->jump != LOOP_NONE && !is_inside(region, node->jump));
}

/* Whether every turn of the loop updates the variable: no path inside the loop goes from its
   head to the jump back without an update. A limit that changes now and then (a speed that
   drops when the score grows) is compared on every turn too, but it does not count them. */
static bool counts_every_turn(const Study *study, const LoopRegion *region) {
    size_t length = region->end - region->head + 1;
    bool *seen = arena_alloc(study->arena, length);
    Vec work;                   /* uint32_t */
    vec_init(&work, study->arena, sizeof(uint32_t));
    *(uint32_t *)vec_push(&work) = region->head;
    for (size_t w = 0; w < work.count; w++) {
        uint32_t n = *(uint32_t *)vec_at(&work, w);
        if (study->is_update[n]) {
            continue;
        }
        if (n == region->end) {
            return false;
        }
        const uint32_t follow[] = { study->graph->nodes[n].next, study->graph->nodes[n].jump };
        for (int i = 0; i < 2; i++) {
            uint32_t to = follow[i];
            if (to != LOOP_NONE && is_inside(region, to) && !seen[to - region->head]) {
                seen[to - region->head] = true;
                *(uint32_t *)vec_push(&work) = to;
            }
        }
    }
    return true;
}

/* Whether a test of the variable ends the loop. */
static bool has_ending_test(const Study *study, const LoopRegion *region) {
    for (uint32_t n = region->head; n <= region->end; n++) {
        if (study->is_test[n] && leaves(region, &study->graph->nodes[n])) {
            return true;
        }
    }
    return false;
}

/* Whether the variable counts the turns of the loop and a test of it ends the loop. */
static bool is_controlled(const Study *study, const LoopRegion *region) {
    return has_ending_test(study, region) && counts_every_turn(study, region);
}

/* Whether the program never comes back to the loop after leaving it to `from`: every path
   from there ends the program. */
static bool is_way_to_end(const Study *study, const LoopRegion *region, uint32_t from) {
    const LoopGraph *graph = study->graph;
    if (from == LOOP_NONE) {
        return true;
    }
    Vec work;                   /* uint32_t */
    vec_init(&work, study->arena, sizeof(uint32_t));
    uint64_t *seen = arena_alloc(study->arena, (graph->node_count / 64 + 1) * sizeof(uint64_t));
    *(uint32_t *)vec_push(&work) = from;
    for (size_t w = 0; w < work.count; w++) {
        uint32_t n = *(uint32_t *)vec_at(&work, w);
        const LoopNode *node = &graph->nodes[n];
        if (node->returns || is_inside(region, n)) {
            return false;
        }
        const uint32_t follow[] = { node->next, node->jump };
        for (int i = 0; i < 2; i++) {
            uint32_t to = follow[i];
            if (to != LOOP_NONE && (seen[to / 64] >> (to % 64) & 1) == 0) {
                seen[to / 64] |= (uint64_t)1 << (to % 64);
                *(uint32_t *)vec_push(&work) = to;
            }
        }
    }
    return true;
}

/* Whether nothing but tests of the variable ends the loop, other than ending the program. */
static bool always_finishes(const Study *study, const LoopRegion *region) {
    for (uint32_t n = region->head; n <= region->end; n++) {
        const LoopNode *node = &study->graph->nodes[n];
        if (study->is_test[n] || !leaves(region, node)) {
            continue;
        }
        bool next_is_fine = node->next == LOOP_NONE || is_inside(region, node->next)
                            || is_way_to_end(study, region, node->next);
        bool jump_is_fine = node->jump == LOOP_NONE || is_inside(region, node->jump)
                            || is_way_to_end(study, region, node->jump);
        if (node->returns || !next_is_fine || !jump_is_fine) {
            return false;
        }
    }
    return true;
}

/* Whether the variable controls a loop around `node`, one that always finishes if
   `is_finishing`. */
static bool is_in_controlled_loop(const Study *study, uint32_t node, bool is_finishing) {
    for (size_t i = 0; i < study->regions->count; i++) {
        const LoopRegion *region = vec_at(study->regions, i);
        if (is_inside(region, node) && is_controlled(study, region)
            && (!is_finishing || always_finishes(study, region))) {
            return true;
        }
    }
    return false;
}

/* Whether a larger loop around `loop` also ends by the variable: `loop` then does a part of
   its count, and a turn of the larger one in which it does nothing is normal. */
static bool is_part_of_larger_count(const Study *study, const LoopRegion *loop) {
    for (size_t i = 0; i < study->regions->count; i++) {
        const LoopRegion *region = vec_at(study->regions, i);
        /* its jump back may come before the end of `loop`, when it is how `loop` ends */
        bool is_around = region->head < loop->head
                             ? region->end >= loop->head
                             : region->head == loop->head && region->end > loop->end;
        if (is_around && has_ending_test(study, region)) {
            return true;
        }
    }
    return false;
}

static bool is_pure_counter(const Study *study) {
    bool has_any = false;
    for (uint32_t n = 0; n < study->graph->node_count; n++) {
        if (study->is_update[n]) {
            has_any = true;
            if (!is_in_controlled_loop(study, n, false)) {
                return false;
            }
        }
    }
    return has_any;
}

/* Whether the counter goes from the head to an update in the loop without a reset. */
static bool counts_from_head(Study *study, const LoopRegion *region) {
    find_exposed(study, region->head);
    for (uint32_t n = region->head; n <= region->end; n++) {
        if (study->is_exposed[n] && study->is_update[n]) {
            return true;
        }
    }
    return false;
}

/* The loops that depend on the value the variable has when their function is entered. */
static Vec find_dependent_loops(Study *study) {
    const LoopGraph *graph = study->graph;
    Vec loops;                  /* LoopRegion */
    vec_init(&loops, study->arena, sizeof(LoopRegion));
    for (size_t i = 0; i < study->regions->count; i++) {
        const LoopRegion *region = vec_at(study->regions, i);
        const Function *owner = graph->nodes[region->head].owner;
        if (!is_controlled(study, region) || !always_finishes(study, region)) {
            continue;
        }
        uint32_t entry = region->head;
        while (entry > 0 && graph->nodes[entry - 1].owner == owner) {
            entry -= 1;
        }
        find_exposed(study, entry);
        if (study->is_exposed[region->head] && counts_from_head(study, region)) {
            *(LoopRegion *)vec_push(&loops) = *region;
        }
    }
    return loops;
}

/* ------------------------------------------------------------------ control variables */

/* Whether every write of the variable is a mov of something that is not another variable's
   value (previous = current follows a value, it does not choose what runs). */
static bool is_set_directly(const LoopGraph *graph, uint32_t variable) {
    RegSet loaded = 0;          /* registers with the contents of some variable */
    for (uint32_t n = 0; n < graph->node_count; n++) {
        const LoopNode *node = &graph->nodes[n];
        if (n > 0 && graph->nodes[n - 1].owner != node->owner) {
            loaded = 0;
        }
        if (node->variable == variable && node->writes
            && (!str_equal(node->instruction->word, STR_LIT("mov"))
                || (value_registers(node) & loaded) != 0)) {
            return false;
        }
        bool is_load = node->variable != LOOP_NONE && node->reads;
        for (int i = 0; i < node->effects.write_count; i++) {
            RegSet written = regset_of(node->effects.writes[i]);
            loaded = is_load ? loaded | written : loaded & ~written;
        }
        if (str_equal(node->instruction->word, STR_LIT("call"))) {
            loaded = 0;
        }
    }
    return true;
}

/* Flags that choose what runs (state, started): only set to values, never computed from
   themselves, and compared with constants. */
static Vec find_control_variables(Study *study) {
    const LoopGraph *graph = study->graph;
    Vec control;                /* uint32_t */
    vec_init(&control, study->arena, sizeof(uint32_t));
    for (uint32_t v = 0; v < graph->variables.count; v++) {
        const LoopVariable *variable = loop_graph_variable(graph, v);
        if (!variable->is_tracked || !variable->is_written || !variable->has_initial) {
            continue;
        }
        study_uses(study, v);
        bool is_computed = false;
        for (uint32_t n = 0; n < graph->node_count; n++) {
            is_computed |= study->is_update[n];
        }
        if (study->is_compared_with_constant && !is_computed && is_set_directly(graph, v)) {
            *(uint32_t *)vec_push(&control) = v;
        }
    }
    return control;
}

/* ------------------------------------------------------------------ findings */

/* The two arrivals a finding shows. */
typedef struct {
    const LoopArrival *clean;       /* with a constant: the initial value or a reset */
    const LoopArrival *leftover;    /* with what counting left */
} Conflict;

static bool is_leftover(const Study *study, const LoopArrival *arrival) {
    return arrival->writer != LOOP_NONE && study->is_update[arrival->writer]
           && is_in_controlled_loop(study, arrival->writer, true);
}

static bool is_clean(const Study *study, const LoopArrival *arrival) {
    return loop_value_is_constant(arrival->value)
           && (arrival->writer == LOOP_NONE || !study->is_update[arrival->writer]);
}

/* Two arrivals at the loop that exclude each other: both with the value the function was
   entered with, or, when the loop runs again in the same call, any of them against a
   leftover of the loop itself. An outer loop that counts with the same variable goes on from
   where the inner one stopped: that is how it is meant to work. */
static bool find_conflict(const Study *study, const Vec *arrivals, const Vec *loops,
                          uint32_t number, Conflict *conflict) {
    const LoopRegion *loop = vec_at(loops, number);
    bool is_nested = is_part_of_larger_count(study, loop);
    for (int same_call = 0; same_call < (is_nested ? 1 : 2); same_call++) {
        for (size_t i = 0; i < arrivals->count; i++) {
            const LoopArrival *leftover = vec_at(arrivals, i);
            if (leftover->loop != number || !is_leftover(study, leftover)
                || (same_call == 0 ? !leftover->is_from_entry
                                   : !is_inside(loop, leftover->writer))) {
                continue;
            }
            for (size_t k = 0; k < arrivals->count; k++) {
                const LoopArrival *clean = vec_at(arrivals, k);
                if (clean->loop == number && is_clean(study, clean)
                    && (same_call != 0 || clean->is_from_entry)
                    && loop_value_is_disjoint(clean->value, leftover->value)) {
                    *conflict = (Conflict){ clean, leftover };
                    return true;
                }
            }
        }
    }
    return false;
}

static Str value_text(Arena *arena, LoopValue value) {
    if (loop_value_is_constant(value)) {
        return str_format(arena, "%lld", (long long)value.low);
    }
    if (!value.has_high) {
        return str_format(arena, "%lld ou mais", (long long)value.low);
    }
    return value.has_low ? str_format(arena, "%lld a %lld", (long long)value.low,
                                      (long long)value.high)
                         : str_format(arena, "%lld ou menos", (long long)value.high);
}

static FindingLocation place_of(const LoopGraph *graph, uint32_t node) {
    const LoopNode *at = &graph->nodes[node];
    return program_location(graph->program, program_site(graph->program, at->unit,
                                                         at->statement));
}

static Str owner_name(const LoopGraph *graph, uint32_t node) {
    const Function *owner = graph->nodes[node].owner;
    return owner != nullptr ? owner->name : STR_LIT("?");
}

/* The functions in progress when the arrival happens, from the entry point (Str). */
static Vec functions_of(Arena *arena, const LoopGraph *graph, const LoopPaths *paths,
                        const LoopArrival *arrival, uint32_t head) {
    Vec calls = loop_paths_calls(arena, paths, arrival->step);
    Vec names;
    vec_init(&names, arena, sizeof(Str));
    for (size_t i = 0; i < calls.count; i++) {
        *(Str *)vec_push(&names) = owner_name(graph, *(uint32_t *)vec_at(&calls, i));
    }
    *(Str *)vec_push(&names) = owner_name(graph, head);
    return names;
}

static Str joined(Arena *arena, const Vec *names) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < names->count; i++) {
        str_builder_append(&text, i > 0 ? STR_LIT(" -> ") : (Str){ 0 });
        str_builder_append(&text, *(Str *)vec_at(names, i));
    }
    return str_builder_result(&text);
}

static void add_place(Finding *finding, FindingLocation place) {
    for (size_t i = 0; i < finding->related.count; i++) {
        const FindingLocation *known = vec_at(&finding->related, i);
        if (known->line == place.line && str_equal(known->file, place.file)) {
            return;
        }
    }
    *(FindingLocation *)vec_push(&finding->related) = place;
}

/* The instruction that wrote the value and the call that entered the function. */
static void add_related(Arena *arena, Finding *finding, const LoopGraph *graph,
                        const LoopPaths *paths, const LoopArrival *arrival) {
    if (arrival->writer != LOOP_NONE) {
        add_place(finding, place_of(graph, arrival->writer));
    }
    Vec calls = loop_paths_calls(arena, paths, arrival->step);
    if (calls.count > 0) {
        add_place(finding, place_of(graph, *(uint32_t *)vec_at(&calls, calls.count - 1)));
    }
}

/* The texts of the finding live in the program's arena, not in the walk's. */
static Finding *make_finding(const LoopGraph *graph, const LoopPaths *paths, uint32_t variable,
                             uint32_t head_node, const Conflict *conflict) {
    Arena *arena = graph->program->arena;
    const LoopVariable *counter = loop_graph_variable(graph, variable);
    const LoopArrival *clean = conflict->clean;
    const LoopArrival *leftover = conflict->leftover;
    Str name = counter->offset == 0
                   ? counter->symbol
                   : str_format(arena, "%.*s+%lld", STR_PRINT(counter->symbol),
                                (long long)counter->offset);
    Str clean_origin = STR_LIT("valor inicial");
    if (clean->writer != LOOP_NONE) {
        FindingLocation reset = place_of(graph, clean->writer);
        clean_origin = str_format(arena, "de %.*s:%d", STR_PRINT(reset.file), reset.line);
    }
    FindingLocation count = place_of(graph, leftover->writer);
    Str counting = str_format(arena, "%.*s:%d, %.*s", STR_PRINT(count.file), count.line,
                              STR_PRINT(owner_name(graph, leftover->writer)));
    Vec leftover_chain = functions_of(arena, graph, paths, leftover, head_node);
    Vec clean_chain = functions_of(arena, graph, paths, clean, head_node);
    Str leftover_path = joined(arena, &leftover_chain);
    Str clean_path = joined(arena, &clean_chain);
    Str clean_value = value_text(arena, clean->value);
    Str leftover_value = value_text(arena, leftover->value);
    /* the same calls can bring both: what differs is what ran before them */
    Str arrivals = str_equal(clean_path, leftover_path)
                       ? str_format(arena, "por %.*s, com %.*s (%.*s), mas com %.*s depois da "
                                           "contagem em %.*s",
                                    STR_PRINT(clean_path), STR_PRINT(clean_value),
                                    STR_PRINT(clean_origin), STR_PRINT(leftover_value),
                                    STR_PRINT(counting))
                       : str_format(arena, "com %.*s (%.*s) por %.*s, mas com %.*s (sobra da "
                                           "contagem em %.*s) por %.*s",
                                    STR_PRINT(clean_value), STR_PRINT(clean_origin),
                                    STR_PRINT(clean_path), STR_PRINT(leftover_value),
                                    STR_PRINT(counting), STR_PRINT(leftover_path));
    Str message = str_format(arena,
                             "%.*s conta as voltas deste laco e pode chegar aqui sem ser "
                             "reiniciado: %.*s; com a sobra, o laco comeca do meio ou nem roda. "
                             "Reinicie %.*s logo antes do laco",
                             STR_PRINT(name), STR_PRINT(arrivals), STR_PRINT(name));
    const LoopNode *head = &graph->nodes[head_node];
    Finding *finding = program_finding(graph->program, "LOOP001", head->unit, head->statement,
                                       message, nullptr);
    finding->subject = name;
    finding->chain = leftover_chain;
    add_related(arena, finding, graph, paths, leftover);
    add_related(arena, finding, graph, paths, clean);
    return finding;
}

static void check_variable(Study *study, uint32_t variable, const Vec *control,
                           FindingList *findings) {
    study_uses(study, variable);
    if (!is_pure_counter(study)) {
        return;
    }
    Vec loops = find_dependent_loops(study);
    if (loops.count == 0) {
        return;
    }
    Arena walk;
    arena_init(&walk, 1 << 20);
    const LoopPaths *paths = loop_paths_walk(&walk, study->graph, variable, control, &loops);
    for (size_t i = 0; paths != nullptr && i < loops.count; i++) {
        Conflict conflict;
        if (find_conflict(study, loop_paths_arrivals(paths), &loops, (uint32_t)i, &conflict)) {
            const LoopRegion *loop = vec_at(&loops, i);
            finding_list_add(findings, make_finding(study->graph, paths, variable, loop->head,
                                                    &conflict));
        }
    }
    arena_free(&walk);
}

FindingList loop_counter_check(const Program *program) {
    FindingList findings;
    finding_list_init(&findings, program->arena);
    LoopGraph graph;
    loop_graph_init(&graph, program);
    if (graph.entry == LOOP_NONE) {
        return findings;
    }
    Arena *arena = program->arena;
    Vec regions = find_regions(arena, &graph);
    Study study = {
        .graph = &graph,
        .arena = arena,
        .regions = &regions,
        .is_test = arena_alloc(arena, graph.node_count),
        .is_update = arena_alloc(arena, graph.node_count),
        .always_resets = arena_alloc(arena, graph.node_count * sizeof(Summary)),
        .is_exposed = arena_alloc(arena, graph.node_count),
    };
    vec_init(&study.work, arena, sizeof(uint32_t));
    Vec control = find_control_variables(&study);
    for (uint32_t v = 0; v < graph.variables.count; v++) {
        const LoopVariable *variable = loop_graph_variable(&graph, v);
        if (variable->is_tracked && variable->is_written) {
            check_variable(&study, v, &control, &findings);
        }
    }
    return findings;
}
