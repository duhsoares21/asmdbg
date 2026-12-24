/*
 * analysis/loop_paths.c — the walk over states described in loop_paths.h.
 *
 * Values, states, frames and steps are interned (base/intern.h): each is a small record made
 * of the numbers of the others. A step is an instruction about to run with a state, inside a
 * frame (a function entered with a state); steps are explored in the order they were found,
 * so the first path to each one is a shortest one.
 */
#include "analysis/loop_paths.h"

#include <string.h>

#include "analysis/mnemonics.h"
#include "base/intern.h"

/* Steps per walk. The projects measured need up to about 125 thousand (MEDICAO5.md). */
constexpr size_t STEP_LIMIT = 1'000'000;

/* Control variables followed at once: each one multiplies the states. */
constexpr size_t CONTROL_LIMIT = 16;

/* Distinct values an instruction may produce before they are widened. */
constexpr int EXACT_VALUES = 3;
constexpr int PRODUCED_LIMIT = 8;

/* A state is an array of numbers: a value for each variable and register, then these. */
typedef enum : uint8_t {
    STATE_COMPARED_LEFT,        /* the two sides of the last cmp, as values */
    STATE_COMPARED_RIGHT,
    STATE_WRITER,               /* the node that wrote the variable */
    STATE_EXTRA_COUNT,
} StateExtra;

constexpr size_t STATE_SIZE = CONTROL_LIMIT + 1 + REG_XMM0 + STATE_EXTRA_COUNT;

typedef struct {
    uint32_t entry;             /* the first node of the function */
    uint32_t state;             /* the state it was entered with */
} Frame;

typedef struct {
    uint32_t frame;
    uint32_t node;
    uint32_t state;
} Step;

/* A state some path leaves a frame with. */
typedef struct {
    uint32_t state;
    uint32_t following;         /* the frame's next one, or LOOP_NONE */
} Exit;

/* A call that entered a frame. */
typedef struct {
    uint32_t step;
    uint32_t following;
} Caller;

typedef struct {
    uint32_t first_exit;
    uint32_t first_caller;
} FrameLinks;

typedef struct {
    uint32_t values[PRODUCED_LIMIT];
    int count;
} Produced;

struct LoopPaths {
    Arena *arena;
    const LoopGraph *graph;
    uint32_t variable;
    const Vec *loops;
    size_t slot_count;          /* tracked variables; the one under study is slot 0 */
    uint32_t slots[CONTROL_LIMIT + 1];
    uint32_t *slot_of;          /* by variable: its slot, or LOOP_NONE */
    int register_count;
    int register_slot[REG_XMM0];    /* by family: its place in the state, or REG_NONE */
    size_t extra;               /* where the StateExtra numbers start */
    size_t state_length;
    bool *is_head;              /* by node */
    bool *is_transparent;       /* by node: running it changes nothing the walk follows */
    bool *is_busy;              /* by body: it reads or writes a followed variable */
    Produced *produced;         /* by node */
    Intern values;              /* LoopValue; number 0 is the unknown value */
    Intern states;
    Intern frames;              /* Frame */
    Intern steps;               /* Step */
    Vec parents;                /* uint32_t, by step: the one before it in its path */
    Vec links;                  /* FrameLinks, by frame */
    Vec exits;                  /* Exit */
    Vec callers;                /* Caller */
    Vec arrivals;               /* LoopArrival */
    Intern arrived;             /* loop and step of each arrival */
};

/* ------------------------------------------------------------------ values */

static LoopValue interval(bool has_low, int64_t low, bool has_high, int64_t high, int bits) {
    LoopValue value = { 0 };
    if ((!has_low && !has_high) || (has_low && (low > LOOP_VALUE_LIMIT || low < -LOOP_VALUE_LIMIT))
        || (has_high && (high > LOOP_VALUE_LIMIT || high < -LOOP_VALUE_LIMIT))) {
        return value;
    }
    value.is_known = true;
    value.has_low = has_low;
    value.has_high = has_high;
    value.low = has_low ? low : 0;
    value.high = has_high ? high : 0;
    value.bits = (uint8_t)bits;
    return value;
}

static LoopValue unknown(void) {
    return interval(false, 0, false, 0, 0);
}

/* A constant as `bits` bits hold it. One past the signed range (200 in a byte) is left
   unknown: signed and unsigned comparisons disagree about it. */
static LoopValue constant_value(int64_t number, int bits) {
    if (bits < 64 && (number >= (int64_t)1 << (bits - 1) || number < -((int64_t)1 << (bits - 1)))) {
        return unknown();
    }
    return interval(true, number, true, number, bits);
}

bool loop_value_is_constant(LoopValue value) {
    return value.is_known && value.has_low && value.has_high && value.low == value.high;
}

bool loop_value_is_disjoint(LoopValue a, LoopValue b) {
    return a.is_known && b.is_known
           && ((a.has_high && b.has_low && a.high < b.low)
               || (b.has_high && a.has_low && b.high < a.low));
}

/* `value` read or written as `bits` bits (0: not known how many). */
static LoopValue with_bits(LoopValue value, int bits) {
    if (!value.is_known || bits == 0) {
        return unknown();
    }
    if (bits > value.bits) {
        /* a 32-bit write clears the top half of the register: fine unless negative */
        if (value.bits != 32 || bits != 64 || !value.has_low || value.low < 0) {
            return unknown();
        }
    } else if (bits < value.bits) {
        int64_t top = (int64_t)1 << (bits - 1);
        if ((value.has_high && value.high >= top) || (value.has_low && value.low < -top)) {
            return unknown();
        }
    }
    value.bits = (uint8_t)bits;
    return value;
}

static LoopValue shifted(LoopValue value, int64_t by) {
    if (!value.is_known) {
        return value;
    }
    return interval(value.has_low, value.low + by, value.has_high, value.high + by, value.bits);
}

typedef enum : uint8_t { ANSWER_NO, ANSWER_YES, ANSWER_UNKNOWN } Answer;

static Answer opposite(Answer answer) {
    return answer == ANSWER_UNKNOWN ? answer : answer == ANSWER_YES ? ANSWER_NO : ANSWER_YES;
}

static bool is_not_negative(LoopValue value) {
    return value.has_low && value.low >= 0;
}

/* Whether a conditional jump after `cmp left, right` is taken. */
static Answer decide(Str jump, LoopValue left, LoopValue right) {
    if (!left.is_known || !right.is_known) {
        return ANSWER_UNKNOWN;
    }
    /* the limits of left - right */
    bool has_low = left.has_low && right.has_high;
    bool has_high = left.has_high && right.has_low;
    int64_t low = has_low ? left.low - right.high : 0;
    int64_t high = has_high ? left.high - right.low : 0;
    Answer is_less = has_high && high < 0 ? ANSWER_YES
                     : has_low && low >= 0 ? ANSWER_NO : ANSWER_UNKNOWN;
    Answer is_less_or_equal = has_high && high <= 0 ? ANSWER_YES
                              : has_low && low > 0 ? ANSWER_NO : ANSWER_UNKNOWN;
    if (mnemonic_in(jump, (const char *const[]){ "je", "jz", "jne", "jnz", nullptr })) {
        Answer is_equal = has_low && has_high && low == 0 && high == 0 ? ANSWER_YES
                          : (has_low && low > 0) || (has_high && high < 0) ? ANSWER_NO
                                                                           : ANSWER_UNKNOWN;
        return str_starts_with(jump, STR_LIT("jn")) ? opposite(is_equal) : is_equal;
    }
    if (mnemonic_in(jump, (const char *const[]){ "jl", "jnge", nullptr })) {
        return is_less;
    }
    if (mnemonic_in(jump, (const char *const[]){ "jge", "jnl", nullptr })) {
        return opposite(is_less);
    }
    if (mnemonic_in(jump, (const char *const[]){ "jle", "jng", nullptr })) {
        return is_less_or_equal;
    }
    if (mnemonic_in(jump, (const char *const[]){ "jg", "jnle", nullptr })) {
        return opposite(is_less_or_equal);
    }
    if (!is_not_negative(left) || !is_not_negative(right)) {
        return ANSWER_UNKNOWN;      /* the rest compares without sign */
    }
    if (mnemonic_in(jump, (const char *const[]){ "jb", "jnae", "jc", nullptr })) {
        return is_less;
    }
    if (mnemonic_in(jump, (const char *const[]){ "jae", "jnb", "jnc", nullptr })) {
        return opposite(is_less);
    }
    if (mnemonic_in(jump, (const char *const[]){ "jbe", "jna", nullptr })) {
        return is_less_or_equal;
    }
    if (mnemonic_in(jump, (const char *const[]){ "ja", "jnbe", nullptr })) {
        return opposite(is_less_or_equal);
    }
    return ANSWER_UNKNOWN;
}

/* `value`, the new result of `node`, or a wider one when the node keeps giving new values
   (growing: they go up). */
static LoopValue widened(LoopPaths *paths, uint32_t node, LoopValue value, bool is_growing) {
    if (!value.is_known) {
        return value;
    }
    Produced *produced = &paths->produced[node];
    uint32_t number = intern_put(&paths->values, &value, nullptr);
    for (int i = 0; i < produced->count; i++) {
        if (produced->values[i] == number) {
            return value;
        }
    }
    if (produced->count == PRODUCED_LIMIT) {
        return unknown();
    }
    if (produced->count >= EXACT_VALUES) {
        bool has_limit = false;
        int64_t limit = 0;
        for (int i = 0; i < produced->count; i++) {
            const LoopValue *old = intern_at(&paths->values, produced->values[i]);
            if (is_growing && old->has_low && (!has_limit || old->low < limit)) {
                has_limit = true;
                limit = old->low;
            } else if (!is_growing && old->has_high && (!has_limit || old->high > limit)) {
                has_limit = true;
                limit = old->high;
            }
        }
        value = is_growing ? interval(has_limit, limit, false, 0, value.bits)
                           : interval(false, 0, has_limit, limit, value.bits);
        number = intern_put(&paths->values, &value, nullptr);
    }
    produced->values[produced->count++] = number;
    return value;
}

/* ------------------------------------------------------------------ what is followed */

static bool is_move(Str mnemonic) {
    return mnemonic_in(mnemonic, (const char *const[]){ "mov", "movzx", "movsx", "movsxd",
                                                        nullptr });
}

/* Instructions whose result (or comparison) the walk computes from their operands. */
static bool is_followed(Str mnemonic) {
    return is_move(mnemonic)
           || mnemonic_in(mnemonic, (const char *const[]){ "add", "sub", "inc", "dec", "cmp",
                                                           "test", nullptr });
}

static bool touches_followed(const LoopPaths *paths, const LoopNode *node) {
    return node->variable != LOOP_NONE && paths->slot_of[node->variable] != LOOP_NONE;
}

/* The registers that carry followed variables, or are compared or moved with them. */
static void choose_registers(LoopPaths *paths) {
    const LoopGraph *graph = paths->graph;
    RegSet chosen = 0;
    RegSet before;
    do {
        before = chosen;
        for (uint32_t n = 0; n < graph->node_count; n++) {
            const NasmOperation *instruction = graph->nodes[n].instruction;
            if (instruction->operand_count == 0 || !is_followed(instruction->word)) {
                continue;
            }
            int destination = effects_operand_family(&instruction->operands[0]);
            if (!touches_followed(paths, &graph->nodes[n])
                && (destination == REG_NONE || !regset_has(chosen, destination))) {
                continue;
            }
            for (size_t i = 0; i < instruction->operand_count; i++) {
                int family = effects_operand_family(&instruction->operands[i]);
                if (family != REG_NONE && family < REG_XMM0 && family != REG_RSP
                    && family != REG_RBP) {
                    chosen |= regset_of(family);
                }
            }
        }
    } while (chosen != before);
    for (int family = 0; family < REG_XMM0; family++) {
        paths->register_slot[family] = regset_has(chosen, family)
                                           ? (int)paths->slot_count + paths->register_count++
                                           : REG_NONE;
    }
}

static bool writes_followed_register(const LoopPaths *paths, const LoopNode *node) {
    for (int i = 0; i < node->effects.write_count; i++) {
        int family = node->effects.writes[i];
        if (family < REG_XMM0 && paths->register_slot[family] != REG_NONE) {
            return true;
        }
    }
    return false;
}

static void classify_nodes(LoopPaths *paths) {
    const LoopGraph *graph = paths->graph;
    paths->is_head = arena_alloc(paths->arena, graph->node_count + 1);
    paths->is_transparent = arena_alloc(paths->arena, graph->node_count + 1);
    paths->is_busy = arena_alloc(paths->arena, graph->bodies.count + 1);
    paths->produced = arena_alloc(paths->arena, graph->node_count * sizeof(Produced));
    for (size_t i = 0; i < paths->loops->count; i++) {
        paths->is_head[((const LoopRegion *)vec_at(paths->loops, i))->head] = true;
    }
    for (uint32_t n = 0; n < graph->node_count; n++) {
        const LoopNode *node = &graph->nodes[n];
        bool leads_to_head = (node->next != LOOP_NONE && paths->is_head[node->next])
                             || (node->jump != LOOP_NONE && paths->is_head[node->jump]);
        bool has_one_way = !node->is_conditional && !node->returns
                           && (node->next == LOOP_NONE) != (node->jump == LOOP_NONE);
        /* the node before a head stays: it tells an arrival from another turn of the loop */
        paths->is_transparent[n] = has_one_way && node->keeps_flags && !leads_to_head
                                   && !paths->is_head[n] && !touches_followed(paths, node)
                                   && !writes_followed_register(paths, node)
                                   && !str_equal(node->instruction->word, STR_LIT("call"));
        if (!touches_followed(paths, node) && !paths->is_head[n]) {
            continue;
        }
        for (size_t b = 0; b < graph->bodies.count; b++) {
            paths->is_busy[b] |= loop_graph_body_has(vec_at(&graph->bodies, b), n);
        }
    }
}

/* ------------------------------------------------------------------ steps */

/* Records a step at the head of a loop reached from `parent`, once for each loop that starts
   there and that `parent` was not already in (another turn of the loop is not an arrival).
   The step may be an old one: a turn of the loop can meet the very state that a later
   arrival brings. */
static void note_arrivals(LoopPaths *paths, uint32_t number, const Step *step,
                          const uint32_t *state, uint32_t parent) {
    const Step *before = parent != LOOP_NONE ? intern_at(&paths->steps, parent) : nullptr;
    if (before != nullptr && before->frame != step->frame) {
        before = nullptr;                       /* the call that entered the function */
    }
    const Frame *frame = intern_at(&paths->frames, step->frame);
    const uint32_t *entered = intern_at(&paths->states, frame->state);
    size_t writer = paths->extra + STATE_WRITER;
    for (uint32_t i = 0; i < paths->loops->count; i++) {
        const LoopRegion *loop = vec_at(paths->loops, i);
        bool is_new = false;
        if (loop->head == step->node
            && (before == nullptr || before->node < loop->head || before->node > loop->end)) {
            intern_put(&paths->arrived, (const uint32_t[]){ i, number }, &is_new);
        }
        if (is_new) {
            *(LoopArrival *)vec_push(&paths->arrivals) = (LoopArrival){
                .loop = i,
                .step = number,
                .value = *(const LoopValue *)intern_at(&paths->values, state[0]),
                .writer = state[writer],
                .is_from_entry = entered[0] == state[0] && entered[writer] == state[writer],
            };
        }
    }
}

/* Adds the step unless it was already found. */
static void push(LoopPaths *paths, uint32_t frame, uint32_t node, const uint32_t *state,
                 uint32_t parent) {
    if (node == LOOP_NONE) {
        return;
    }
    for (uint32_t i = 0; paths->is_transparent[node]; i++) {
        const LoopNode *here = &paths->graph->nodes[node];
        node = here->next != LOOP_NONE ? here->next : here->jump;
        if (i == paths->graph->node_count) {
            return;                             /* jmp $: nothing more happens there */
        }
    }
    Step step = { frame, node, intern_put(&paths->states, state, nullptr) };
    bool is_new;
    uint32_t number = intern_put(&paths->steps, &step, &is_new);
    if (is_new) {
        *(uint32_t *)vec_push(&paths->parents) = parent;
    }
    if (paths->is_head[node]) {
        note_arrivals(paths, number, &step, state, parent);
    }
}

/* The state a function is entered with or left in: nobody uses flags across calls. */
static void forget_comparison(const LoopPaths *paths, uint32_t *state) {
    state[paths->extra + STATE_COMPARED_LEFT] = 0;
    state[paths->extra + STATE_COMPARED_RIGHT] = 0;
}

static void leave_frame(LoopPaths *paths, const Step *step, uint32_t *state) {
    forget_comparison(paths, state);
    uint32_t number = intern_put(&paths->states, state, nullptr);
    FrameLinks *links = vec_at(&paths->links, step->frame);
    for (uint32_t e = links->first_exit; e != LOOP_NONE;) {
        const Exit *exit = vec_at(&paths->exits, e);
        if (exit->state == number) {
            return;
        }
        e = exit->following;
    }
    *(Exit *)vec_push(&paths->exits) = (Exit){ number, links->first_exit };
    links->first_exit = (uint32_t)paths->exits.count - 1;
    for (uint32_t c = links->first_caller; c != LOOP_NONE;) {
        Caller caller = *(const Caller *)vec_at(&paths->callers, c);
        Step call = *(const Step *)intern_at(&paths->steps, caller.step);
        push(paths, call.frame, paths->graph->nodes[call.node].next, state, caller.step);
        c = caller.following;
    }
}

static uint32_t enter_frame(LoopPaths *paths, uint32_t entry, const uint32_t *state) {
    Frame frame = { entry, intern_put(&paths->states, state, nullptr) };
    bool is_new;
    uint32_t number = intern_put(&paths->frames, &frame, &is_new);
    if (is_new) {
        *(FrameLinks *)vec_push(&paths->links) = (FrameLinks){ LOOP_NONE, LOOP_NONE };
    }
    return number;
}

static void lose_registers(const LoopPaths *paths, RegSet lost, uint32_t *state) {
    for (int family = 0; family < REG_XMM0; family++) {
        if (paths->register_slot[family] != REG_NONE && regset_has(lost, family)) {
            state[paths->register_slot[family]] = 0;
        }
    }
}

static void run_call(LoopPaths *paths, uint32_t number, const Step *step, uint32_t *state) {
    const LoopGraph *graph = paths->graph;
    const LoopNode *node = &graph->nodes[step->node];
    forget_comparison(paths, state);
    uint32_t body = node->call != LOOP_NONE ? graph->body_of[node->call] : LOOP_NONE;
    if (body == LOOP_NONE || !paths->is_busy[body]) {
        RegSet kept = regset_of(REG_RBX) | regset_of(REG_R12) | regset_of(REG_R13)
                      | regset_of(REG_R14) | regset_of(REG_R15);
        lose_registers(paths, body == LOOP_NONE
                                  ? ~kept
                                  : ((const LoopBody *)vec_at(&graph->bodies, body))->clobbered,
                       state);
        push(paths, step->frame, node->next, state, number);
        return;
    }
    uint32_t frame = enter_frame(paths, node->call, state);
    push(paths, frame, node->call, state, number);
    FrameLinks *links = vec_at(&paths->links, frame);
    *(Caller *)vec_push(&paths->callers) = (Caller){ number, links->first_caller };
    links->first_caller = (uint32_t)paths->callers.count - 1;
    /* results already known; a push may add none to this frame, so the list is stable */
    for (uint32_t e = links->first_exit; e != LOOP_NONE;) {
        Exit exit = *(const Exit *)vec_at(&paths->exits, e);
        uint32_t left[STATE_SIZE];
        memcpy(left, intern_at(&paths->states, exit.state), paths->state_length * sizeof *left);
        push(paths, step->frame, node->next, left, number);
        e = exit.following;
    }
}

/* ------------------------------------------------------------------ instructions */

/* How many bits an operand of `node` has; 0 when it cannot be told. */
static int operand_bits(const LoopNode *node, const NasmOperand *operand) {
    if (operand->kind == NASM_OPERAND_REGISTER) {
        return operand->reg.width;
    }
    if (operand->kind == NASM_OPERAND_MEMORY) {
        return node->access_bits;
    }
    /* an immediate has the size of the operand next to it */
    const NasmOperand *first = &node->instruction->operands[0];
    return first != operand ? operand_bits(node, first) : 0;
}

static LoopValue operand_value(const LoopPaths *paths, const LoopNode *node,
                               const NasmOperand *operand, const uint32_t *state) {
    int bits = operand_bits(node, operand);
    if (operand->kind == NASM_OPERAND_IMMEDIATE) {
        return node->has_constant && bits > 0 ? constant_value(node->constant, bits) : unknown();
    }
    if (operand->kind == NASM_OPERAND_REGISTER) {
        int family = effects_operand_family(operand);
        if (family == REG_NONE || family >= REG_XMM0 || operand->reg.is_high
            || paths->register_slot[family] == REG_NONE) {
            return unknown();
        }
        const LoopValue *held = intern_at(&paths->values, state[paths->register_slot[family]]);
        return with_bits(*held, bits);
    }
    if (node->variable == LOOP_NONE) {
        return unknown();
    }
    uint32_t slot = paths->slot_of[node->variable];
    if (slot != LOOP_NONE) {
        return with_bits(*(const LoopValue *)intern_at(&paths->values, state[slot]), bits);
    }
    /* a variable nobody writes is a constant */
    const LoopVariable *variable = loop_graph_variable(paths->graph, node->variable);
    return variable->is_tracked && !variable->is_written && variable->has_initial
               ? with_bits(constant_value(variable->initial, variable->initial_bits), bits)
               : unknown();
}

/* What a move, inc, dec, add, sub or xor r, r leaves in its first operand. */
static LoopValue result_of(LoopPaths *paths, uint32_t number, const uint32_t *state) {
    const LoopNode *node = &paths->graph->nodes[number];
    const NasmOperation *instruction = node->instruction;
    Str mnemonic = instruction->word;
    const NasmOperand *operands = instruction->operands;
    if (instruction->operand_count == 0) {
        return unknown();
    }
    int bits = operand_bits(node, &operands[0]);
    if (is_move(mnemonic) && instruction->operand_count == 2) {
        if (operands[1].kind == NASM_OPERAND_IMMEDIATE) {
            return operand_value(paths, node, &operands[1], state);
        }
        bool is_extending = !str_equal(mnemonic, STR_LIT("mov"));
        LoopValue value = operand_value(paths, node, &operands[1], state);
        if (is_extending && value.is_known) {
            if (str_equal(mnemonic, STR_LIT("movzx")) && !is_not_negative(value)) {
                return unknown();
            }
            value.bits = (uint8_t)bits;
            return value;
        }
        return with_bits(value, bits);
    }
    bool is_inc = str_equal(mnemonic, STR_LIT("inc"));
    bool is_add = str_equal(mnemonic, STR_LIT("add"));
    if (is_inc || str_equal(mnemonic, STR_LIT("dec"))) {
        LoopValue value = shifted(operand_value(paths, node, &operands[0], state),
                                  is_inc ? 1 : -1);
        return widened(paths, number, value, is_inc);
    }
    if ((is_add || str_equal(mnemonic, STR_LIT("sub"))) && instruction->operand_count == 2) {
        LoopValue by = operand_value(paths, node, &operands[1], state);
        if (loop_value_is_constant(by)) {
            int64_t distance = is_add ? by.low : -by.low;
            LoopValue value = shifted(operand_value(paths, node, &operands[0], state), distance);
            return widened(paths, number, value, distance > 0);
        }
        return unknown();
    }
    bool is_zeroing = str_equal(mnemonic, STR_LIT("xor")) && instruction->operand_count == 2
                      && operands[0].kind == NASM_OPERAND_REGISTER
                      && operands[1].kind == NASM_OPERAND_REGISTER
                      && str_equal(nasm_register_name(&operands[0].reg),
                                   nasm_register_name(&operands[1].reg));
    return is_zeroing ? constant_value(0, bits) : unknown();
}

/* cmp a, b, or test r, r (which compares r with 0); any other instruction that changes the
   flags leaves nothing known about them. */
static void compare(LoopPaths *paths, const LoopNode *node, const uint32_t *before,
                    uint32_t *state) {
    if (node->keeps_flags) {
        return;
    }
    forget_comparison(paths, state);
    const NasmOperation *instruction = node->instruction;
    if (instruction->operand_count != 2) {
        return;
    }
    const NasmOperand *operands = instruction->operands;
    LoopValue left = operand_value(paths, node, &operands[0], before);
    LoopValue right;
    if (str_equal(instruction->word, STR_LIT("cmp"))) {
        right = operand_value(paths, node, &operands[1], before);
    } else if (str_equal(instruction->word, STR_LIT("test"))
               && operands[0].kind == NASM_OPERAND_REGISTER
               && operands[1].kind == NASM_OPERAND_REGISTER
               && str_equal(nasm_register_name(&operands[0].reg),
                            nasm_register_name(&operands[1].reg))) {
        right = constant_value(0, 64);
    } else {
        return;
    }
    state[paths->extra + STATE_COMPARED_LEFT] = intern_put(&paths->values, &left, nullptr);
    state[paths->extra + STATE_COMPARED_RIGHT] = intern_put(&paths->values, &right, nullptr);
}

static void run_plain(LoopPaths *paths, uint32_t number, const Step *step, uint32_t *state) {
    const LoopNode *node = &paths->graph->nodes[step->node];
    uint32_t before[STATE_SIZE];
    memcpy(before, state, paths->state_length * sizeof *before);
    compare(paths, node, before, state);
    LoopValue result = result_of(paths, step->node, before);
    uint32_t result_number = intern_put(&paths->values, &result, nullptr);
    int destination = node->instruction->operand_count > 0
                          ? effects_operand_family(&node->instruction->operands[0])
                          : REG_NONE;
    bool is_high = destination != REG_NONE && node->instruction->operands[0].reg.is_high;
    for (int i = 0; i < node->effects.write_count; i++) {
        int family = node->effects.writes[i];
        if (family < REG_XMM0 && paths->register_slot[family] != REG_NONE) {
            state[paths->register_slot[family]] = family == destination && !is_high
                                                      ? result_number : 0;
        }
    }
    if (node->writes && touches_followed(paths, node)) {
        uint32_t slot = paths->slot_of[node->variable];
        state[slot] = result_number;
        if (slot == 0) {
            state[paths->extra + STATE_WRITER] = step->node;
        }
    }
    push(paths, step->frame, node->next, state, number);
}

static void run_conditional(LoopPaths *paths, uint32_t number, const Step *step,
                            uint32_t *state) {
    const LoopNode *node = &paths->graph->nodes[step->node];
    Str mnemonic = node->instruction->word;
    const LoopValue *left = intern_at(&paths->values, state[paths->extra + STATE_COMPARED_LEFT]);
    const LoopValue *right = intern_at(&paths->values,
                                       state[paths->extra + STATE_COMPARED_RIGHT]);
    Answer is_taken = decide(mnemonic, *left, *right);
    if (str_starts_with(mnemonic, STR_LIT("loop"))) {
        lose_registers(paths, regset_of(REG_RCX), state);
    }
    if (is_taken != ANSWER_NO) {
        push(paths, step->frame, node->jump, state, number);
    }
    if (is_taken != ANSWER_YES) {
        push(paths, step->frame, node->next, state, number);
    }
}

static void run_step(LoopPaths *paths, uint32_t number) {
    Step step = *(const Step *)intern_at(&paths->steps, number);
    const LoopNode *node = &paths->graph->nodes[step.node];
    uint32_t state[STATE_SIZE];
    memcpy(state, intern_at(&paths->states, step.state), paths->state_length * sizeof *state);
    if (node->returns) {
        leave_frame(paths, &step, state);
    } else if (str_equal(node->instruction->word, STR_LIT("call"))) {
        run_call(paths, number, &step, state);
    } else if (node->is_conditional) {
        run_conditional(paths, number, &step, state);
    } else if (str_equal(node->instruction->word, STR_LIT("jmp"))) {
        push(paths, step.frame, node->jump, state, number);
    } else {
        run_plain(paths, number, &step, state);
    }
}

/* ------------------------------------------------------------------ the walk */

static void init_tables(LoopPaths *paths) {
    Arena *arena = paths->arena;
    paths->extra = paths->slot_count + (size_t)paths->register_count;
    paths->state_length = paths->extra + STATE_EXTRA_COUNT;
    intern_init(&paths->values, arena, sizeof(LoopValue));
    intern_init(&paths->states, arena, paths->state_length * sizeof(uint32_t));
    intern_init(&paths->frames, arena, sizeof(Frame));
    intern_init(&paths->steps, arena, sizeof(Step));
    vec_init(&paths->parents, arena, sizeof(uint32_t));
    vec_init(&paths->links, arena, sizeof(FrameLinks));
    vec_init(&paths->exits, arena, sizeof(Exit));
    vec_init(&paths->callers, arena, sizeof(Caller));
    vec_init(&paths->arrivals, arena, sizeof(LoopArrival));
    intern_init(&paths->arrived, arena, 2 * sizeof(uint32_t));
    LoopValue nothing = unknown();
    intern_put(&paths->values, &nothing, nullptr);
}

const LoopPaths *loop_paths_walk(Arena *arena, const LoopGraph *graph, uint32_t variable,
                                 const Vec *control, const Vec *loops) {
    LoopPaths *paths = arena_alloc(arena, sizeof *paths);
    paths->arena = arena;
    paths->graph = graph;
    paths->variable = variable;
    paths->loops = loops;
    paths->slot_of = arena_alloc(arena, graph->variables.count * sizeof(uint32_t));
    for (size_t v = 0; v < graph->variables.count; v++) {
        paths->slot_of[v] = LOOP_NONE;
    }
    paths->slots[paths->slot_count++] = variable;
    for (size_t c = 0; c < control->count && c < CONTROL_LIMIT; c++) {
        paths->slots[paths->slot_count++] = *(uint32_t *)vec_at(control, c);
    }
    for (size_t s = 0; s < paths->slot_count; s++) {
        paths->slot_of[paths->slots[s]] = (uint32_t)s;
    }
    choose_registers(paths);
    classify_nodes(paths);
    init_tables(paths);

    uint32_t state[STATE_SIZE] = { 0 };
    for (size_t s = 0; s < paths->slot_count; s++) {
        const LoopVariable *followed = loop_graph_variable(graph, paths->slots[s]);
        LoopValue initial = followed->has_initial
                                ? constant_value(followed->initial, followed->initial_bits)
                                : unknown();
        state[s] = intern_put(&paths->values, &initial, nullptr);
    }
    state[paths->extra + STATE_WRITER] = LOOP_NONE;
    push(paths, enter_frame(paths, graph->entry, state), graph->entry, state, LOOP_NONE);
    for (uint32_t number = 0; number < paths->steps.records.count; number++) {
        if (paths->steps.records.count > STEP_LIMIT) {
            return nullptr;
        }
        run_step(paths, number);
    }
    return paths;
}

const Vec *loop_paths_arrivals(const LoopPaths *paths) {
    return &paths->arrivals;
}

Vec loop_paths_calls(Arena *arena, const LoopPaths *paths, uint32_t step) {
    Vec inner_first;            /* uint32_t */
    vec_init(&inner_first, arena, sizeof(uint32_t));
    uint32_t frame = ((const Step *)intern_at(&paths->steps, step))->frame;
    for (uint32_t at = *(uint32_t *)vec_at(&paths->parents, step); at != LOOP_NONE;
         at = *(uint32_t *)vec_at(&paths->parents, at)) {
        const Step *before = intern_at(&paths->steps, at);
        if (before->frame != frame) {           /* the call that entered the frame */
            *(uint32_t *)vec_push(&inner_first) = before->node;
            frame = before->frame;
        }
    }
    Vec calls;
    vec_init(&calls, arena, sizeof(uint32_t));
    for (size_t i = inner_first.count; i > 0; i--) {
        *(uint32_t *)vec_push(&calls) = *(uint32_t *)vec_at(&inner_first, i - 1);
    }
    return calls;
}
