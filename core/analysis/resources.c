/*
 * analysis/resources.c — constructors and destructors by name, and the walk that follows
 * each new pointer until it is tested.
 *
 * A state maps a place (a 64-bit register, or a global written [symbol]) to the constructor
 * calls whose unchecked result it may hold. The calls are named by their statement, and a
 * set of them is a sorted array.
 */
#include "analysis/resources.h"

#include <stdlib.h>
#include <string.h>

#include "analysis/effects.h"
#include "analysis/flow.h"
#include "analysis/mnemonics.h"

static const char *const CREATION_VERBS[] = {
    "Create", "Open", "Load", "New", "Alloc", "Dup", "Duplicate", "Clone", nullptr,
};
static const char *const RELEASE_VERBS[] = {
    "Destroy", "Close", "Free", "Delete", "Release", "Unload", "Dispose", nullptr,
};
static const char *const C_CONSTRUCTORS[] = {
    "malloc", "calloc", "realloc", "strdup", "strndup", "fopen", "SDL_malloc", "SDL_calloc",
    "SDL_strdup", nullptr,
};
static const char *const C_DESTRUCTORS[] = { "free", "fclose", "SDL_free", nullptr };

/* The release verb that goes with each creation verb, in CREATION_VERBS order. */
static const char *const PAIRED_VERBS[] = {
    "Destroy", "Close", "Destroy", "Delete", "Free", "Free", "Free", "Destroy",
};

/* MIX_Quit destroys the objects still alive, as its documentation says
   (https://wiki.libsdl.org/SDL3_mixer/MIX_Quit). */
static const char *const MIX_QUIT_TYPES[] = {
    "MIX_Mixer", "MIX_Track", "MIX_Audio", "MIX_Group", "MIX_AudioDecoder", nullptr,
};

static Str base_name(Str name) {
    return str_ends_with(name, STR_LIT("_sysv")) ? str_slice(name, 0, name.length - 5) : name;
}

static bool is_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_lower(char c) {
    return c >= 'a' && c <= 'z';
}

/* (?:^|_|[a-z])(VERB)(?=[A-Z_]|$): the first verb of `verbs` that starts a word of `name`
   (at the start, after '_' or after a lower case letter) and ends one. */
static bool find_verb(Str name, const char *const *verbs, size_t *at, size_t *verb) {
    for (size_t p = 0; p < name.length; p++) {
        if (p > 0 && name.data[p - 1] != '_' && !is_lower(name.data[p - 1])) {
            continue;
        }
        for (size_t v = 0; verbs[v] != nullptr; v++) {
            Str word = str_from_cstr(verbs[v]);
            if (!str_starts_with(str_slice(name, p, name.length), word)) {
                continue;
            }
            size_t end = p + word.length;
            if (end == name.length || is_upper(name.data[end]) || name.data[end] == '_') {
                *at = p;
                *verb = v;
                return true;
            }
        }
    }
    return false;
}

static bool is_constructor(Str name, const CFunction *function) {
    if (function == nullptr || function->result.kind != CTYPE_POINTER) {
        return false;
    }
    Str base = base_name(name);
    size_t at;
    size_t verb;
    return mnemonic_in(base, C_CONSTRUCTORS) || find_verb(base, CREATION_VERBS, &at, &verb);
}

/* The destructor a constructor's name suggests: SDL_CreateWindow -> SDL_DestroyWindow. */
static Str guess_destructor(Arena *arena, Str name) {
    Str base = base_name(name);
    size_t at;
    size_t verb;
    if (!find_verb(base, CREATION_VERBS, &at, &verb)) {
        return STR_LIT("free");
    }
    Str word = str_from_cstr(CREATION_VERBS[verb]);
    return str_format(arena, "%.*s%s%.*s", (int)at, base.data, PAIRED_VERBS[verb],
                      STR_PRINT(str_slice(base, at + word.length, base.length)));
}

static Str pointer_base(CType type) {
    return type.base.length > 0 ? type.base : STR_LIT("void");
}

typedef struct {
    const Program *program;
    const Prototypes *prototypes;
    Arena *arena;
} Resources;

/* The prototype of an external callee, or nullptr. */
static const CFunction *external_prototype(const Resources *resources, Str name) {
    if (name.length == 0 || program_is_internal(resources->program, name)) {
        return nullptr;
    }
    return prototypes_function(resources->prototypes, name);
}

/* ------------------------------------------------------------------ RES002 */

typedef struct {
    Str type;
    Vec sites;                  /* Site: the constructor calls */
} Created;

typedef struct {
    size_t unit;
    size_t statement;
    Str name;
} CallSite;

static int compare_created(const void *a, const void *b) {
    Str x = ((const Created *)a)->type;
    Str y = ((const Created *)b)->type;
    size_t length = x.length < y.length ? x.length : y.length;
    int by_bytes = memcmp(x.data, y.data, length);
    if (by_bytes != 0) {
        return by_bytes;
    }
    return x.length < y.length ? -1 : x.length > y.length;
}

static void check_unreleased(const Resources *resources, FindingList *findings) {
    const Program *program = resources->program;
    Arena *arena = resources->arena;
    Vec created;                /* Created */
    vec_init(&created, arena, sizeof(Created));
    Map released;               /* type -> non-null */
    map_init(&released, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *view = program_unit(program, u);
        for (size_t s = 0; s < view->sections.count; s++) {
            const Vec *order = &((ProgramSection *)vec_at(&view->sections, s))->statements;
            for (size_t k = 0; k < order->count; k++) {
                size_t i = *(size_t *)vec_at(order, k);
                const NasmOperation *op = program_instruction(program, u, i);
                if (op == nullptr || !str_equal(op->word, STR_LIT("call"))) {
                    continue;
                }
                Str name = program_target(program, u, op).name;
                const CFunction *function = external_prototype(resources, name);
                if (is_constructor(name, function)) {
                    Str type = pointer_base(function->result);
                    Created *entry = nullptr;
                    for (size_t c = 0; c < created.count && entry == nullptr; c++) {
                        Created *candidate = vec_at(&created, c);
                        if (str_equal(candidate->type, type)) {
                            entry = candidate;
                        }
                    }
                    if (entry == nullptr) {
                        entry = vec_push(&created);
                        entry->type = type;
                        vec_init(&entry->sites, arena, sizeof(CallSite));
                    }
                    *(CallSite *)vec_push(&entry->sites) = (CallSite){ u, i, name };
                }
                Str base = base_name(name);
                size_t at;
                size_t verb;
                bool is_destructor = function != nullptr
                                     && (mnemonic_in(base, C_DESTRUCTORS)
                                         || find_verb(base, RELEASE_VERBS, &at, &verb));
                for (size_t p = 0; is_destructor && p < function->parameters.count; p++) {
                    CType type = ((CParameter *)vec_at(&function->parameters, p))->type;
                    if (type.kind == CTYPE_POINTER) {
                        map_put(&released, pointer_base(type), (void *)1);
                    }
                }
                if (name.length > 0 && !program_is_internal(program, name)
                    && str_equal(base, STR_LIT("MIX_Quit"))) {
                    for (const char *const *type = MIX_QUIT_TYPES; *type != nullptr; type++) {
                        map_put(&released, str_from_cstr(*type), (void *)1);
                    }
                }
            }
        }
    }
    qsort(created.items, created.count, sizeof(Created), compare_created);
    bool releases_void = map_get(&released, STR_LIT("void")) != nullptr;
    for (size_t c = 0; c < created.count; c++) {
        const Created *entry = vec_at(&created, c);
        bool is_untyped = str_equal(entry->type, STR_LIT("void"))
                          || str_equal(entry->type, STR_LIT("char"));
        if (map_get(&released, entry->type) != nullptr || (is_untyped && releases_void)) {
            continue;
        }
        const CallSite *first = vec_at(&entry->sites, 0);
        Str more = entry->sites.count > 1
                       ? str_format(arena, " (e mais %zu criacao(oes))", entry->sites.count - 1)
                       : (Str){ 0 };
        Str message = str_format(arena, "%.*s cria %.*s*%.*s, mas nenhuma funcao que libera %.*s* "
                                        "e chamada no projeto; chame a funcao de liberacao (ex.: "
                                        "%.*s) no encerramento ou antes de recriar",
                                 STR_PRINT(first->name), STR_PRINT(entry->type), STR_PRINT(more),
                                 STR_PRINT(entry->type),
                                 STR_PRINT(guess_destructor(arena, first->name)));
        Finding *finding = program_finding(program, "RES002", first->unit, first->statement,
                                           message, nullptr);
        for (size_t s = 1; s < entry->sites.count; s++) {
            const CallSite *site = vec_at(&entry->sites, s);
            *(FindingLocation *)vec_push(&finding->related) = program_location(
                program, program_site(program, site->unit, site->statement));
        }
        finding->subject = entry->type;
        finding_list_add(findings, finding);
    }
}

/* ------------------------------------------------------------------ RES001 */

/* A place: a 64-bit general register, or a global written as [symbol]. */
typedef struct {
    int family;                 /* REG_NONE for a global */
    Str symbol;
} Place;

/* A set of constructor calls (statements), sorted. */
typedef struct {
    const size_t *items;
    size_t count;
} Sites;

typedef struct {
    Place place;
    Sites sites;                /* never empty */
} Holding;

typedef struct {
    Holding *items;             /* room for count + 1 */
    size_t count;
} PointerState;

static bool same_place(Place a, Place b) {
    return a.family == b.family && str_equal(a.symbol, b.symbol);
}

static bool is_global(Place place) {
    return place.family == REG_NONE;
}

static bool sites_equal(Sites a, Sites b) {
    return a.count == b.count && memcmp(a.items, b.items, a.count * sizeof(size_t)) == 0;
}

static Sites sites_union(Arena *arena, Sites a, Sites b) {
    size_t *items = arena_alloc(arena, (a.count + b.count + 1) * sizeof(size_t));
    size_t count = 0;
    size_t i = 0;
    size_t j = 0;
    while (i < a.count || j < b.count) {
        if (j == b.count || (i < a.count && a.items[i] < b.items[j])) {
            items[count++] = a.items[i++];
        } else if (i == a.count || b.items[j] < a.items[i]) {
            items[count++] = b.items[j++];
        } else {
            items[count++] = a.items[i++];
            j += 1;
        }
    }
    return (Sites){ items, count };
}

static bool sites_has(Sites sites, size_t site) {
    for (size_t i = 0; i < sites.count; i++) {
        if (sites.items[i] == site) {
            return true;
        }
    }
    return false;
}

static Sites sites_minus(Arena *arena, Sites a, Sites b) {
    size_t *items = arena_alloc(arena, (a.count + 1) * sizeof(size_t));
    size_t count = 0;
    for (size_t i = 0; i < a.count; i++) {
        if (!sites_has(b, a.items[i])) {
            items[count++] = a.items[i];
        }
    }
    return (Sites){ items, count };
}

static PointerState copy_pointer_state(Arena *arena, PointerState state) {
    Holding *items = arena_alloc(arena, (state.count + 1) * sizeof(Holding));
    memcpy(items, state.items, state.count * sizeof(Holding));
    return (PointerState){ items, state.count };
}

static Holding *find_holding(PointerState *state, Place place) {
    for (size_t i = 0; i < state->count; i++) {
        if (same_place(state->items[i].place, place)) {
            return &state->items[i];
        }
    }
    return nullptr;
}

static Sites sites_at(PointerState *state, Place place) {
    Holding *holding = find_holding(state, place);
    return holding != nullptr ? holding->sites : (Sites){ 0 };
}

static void remove_place(PointerState *state, Place place) {
    Holding *holding = find_holding(state, place);
    if (holding != nullptr) {
        *holding = state->items[--state->count];
    }
}

/* Sets a place; the array has room for one more. */
static void set_place(PointerState *state, Place place, Sites sites) {
    Holding *holding = find_holding(state, place);
    if (holding != nullptr) {
        holding->sites = sites;
    } else {
        state->items[state->count++] = (Holding){ place, sites };
    }
}

static bool states_equal(PointerState a, PointerState b) {
    if (a.count != b.count) {
        return false;
    }
    for (size_t i = 0; i < a.count; i++) {
        Holding *other = find_holding(&b, a.items[i].place);
        if (other == nullptr || !sites_equal(a.items[i].sites, other->sites)) {
            return false;
        }
    }
    return true;
}

/* [symbol]: the global place of a memory operand that is just a symbol. */
static bool global_place(const NasmOperand *operand, Place *place) {
    if (operand->kind != NASM_OPERAND_MEMORY) {
        return false;
    }
    const NasmMemory *memory = &operand->memory;
    if (memory->base != nullptr || memory->index != nullptr || memory->displacement == nullptr
        || memory->displacement->root == nullptr
        || memory->displacement->root->kind != NASM_NODE_SYMBOL) {
        return false;
    }
    *place = (Place){ REG_NONE, memory->displacement->root->text };
    return true;
}

static bool place_of(const NasmOperand *operand, Place *place) {
    if (operand->kind == NASM_OPERAND_REGISTER && operand->reg.bank == NASM_BANK_GPR
        && operand->reg.width == 64) {
        *place = (Place){ regset_family(&operand->reg), (Str){ 0 } };
        return true;
    }
    return global_place(operand, place);
}

typedef struct {
    const Resources *resources;
    const Function *function;
    size_t unit;
    Arena *arena;
    Vec created;                /* size_t: constructor calls, in the order found */
    Str *created_name;          /* [statement] */
    bool *is_used;              /* [statement] */
    bool *is_reported;          /* [statement] */
    FindingList *findings;
} Walk;

static void mark_used(Walk *walk, Sites sites) {
    for (size_t i = 0; i < sites.count; i++) {
        walk->is_used[sites.items[i]] = true;
    }
}

/* Takes `sites` out of every place; places left with none are dropped. */
static void drop_sites(Walk *walk, PointerState *state, Sites sites) {
    for (size_t i = 0; i < state->count;) {
        state->items[i].sites = sites_minus(walk->arena, state->items[i].sites, sites);
        if (state->items[i].sites.count == 0) {
            state->items[i] = state->items[--state->count];
        } else {
            i += 1;
        }
    }
}

/* One RES001 per constructor call, at the first place it is misused. `message` has a %.*s
   for the constructor's name. The Python version walked the calls in the order of a set;
   here they go by statement. */
static void report_misuse(Walk *walk, size_t statement, Sites sites, const char *message) {
    const Program *program = walk->resources->program;
    for (size_t i = 0; i < sites.count; i++) {
        size_t site = sites.items[i];
        if (walk->is_reported[site]) {
            continue;
        }
        walk->is_reported[site] = true;
        Str name = walk->created_name[site];
        Finding *finding = program_finding(program, "RES001", walk->unit, statement,
                                           str_format(walk->arena, message, STR_PRINT(name)),
                                           walk->function);
        *(FindingLocation *)vec_push(&finding->related) = program_location(
            program, program_site(program, walk->unit, site));
        finding->subject = name;
        finding_list_add(walk->findings, finding);
    }
}

static PointerState step_call(Walk *walk, size_t i, const NasmOperation *instruction,
                              PointerState state) {
    const Resources *resources = walk->resources;
    const Program *program = resources->program;
    Target target = program_target(program, walk->unit, instruction);
    const CFunction *function = external_prototype(resources, target.name);
    if (function != nullptr) {
        const Abi *abi = project_abi_of(program->project, target.name, false);
        size_t count = function->parameters.count;
        bool *is_float = arena_alloc(walk->arena, count + 1);
        int *registers = arena_alloc(walk->arena, (count + 1) * sizeof(int));
        for (size_t p = 0; p < count; p++) {
            is_float[p] = ((CParameter *)vec_at(&function->parameters, p))->type.kind
                          == CTYPE_FLOAT;
        }
        abi_argument_registers(abi, is_float, count, registers);
        for (size_t p = 0; p < count; p++) {
            if (registers[p] == REG_NONE) {
                continue;
            }
            Sites sites = sites_at(&state, (Place){ registers[p], (Str){ 0 } });
            if (sites.count == 0) {
                continue;
            }
            mark_used(walk, sites);
            if (((CParameter *)vec_at(&function->parameters, p))->type.kind == CTYPE_POINTER) {
                Str message = str_format(walk->arena, "o ponteiro devolvido por %%.*s (pode ser "
                                                      "NULL) e passado a %.*s sem verificacao; "
                                                      "teste-o (test rax, rax / jz erro) logo apos "
                                                      "a criacao",
                                         STR_PRINT(target.name));
                report_misuse(walk, i, sites, str_to_cstr(walk->arena, message));
                drop_sites(walk, &state, sites);
            }
        }
    } else {
        for (size_t h = 0; h < state.count; h++) {
            if (!is_global(state.items[h].place)) {
                mark_used(walk, state.items[h].sites);
            }
        }
    }
    /* After the call only the callee-saved registers keep their value, and globals when the
       callee is a known external function. */
    RegSet kept = program->project->internal_abi->callee_saved;
    size_t count = 0;
    for (size_t h = 0; h < state.count; h++) {
        Place place = state.items[h].place;
        bool keeps = is_global(place) ? function != nullptr : regset_has(kept, place.family);
        if (keeps) {
            state.items[count++] = state.items[h];
        }
    }
    state.count = count;
    if (function != nullptr && is_constructor(target.name, function)) {
        if (walk->created_name[i].length == 0) {
            *(size_t *)vec_push(&walk->created) = i;
        }
        walk->created_name[i] = target.name;
        size_t *site = arena_alloc(walk->arena, sizeof(size_t));
        *site = i;
        set_place(&state, (Place){ REG_RAX, (Str){ 0 } }, (Sites){ site, 1 });
    }
    return state;
}

static PointerState step(Walk *walk, size_t i, const NasmOperation *instruction,
                         PointerState state) {
    if (str_equal(instruction->word, STR_LIT("call"))) {
        return step_call(walk, i, instruction, state);
    }
    Str m = instruction->word;
    size_t count = instruction->operand_count;
    const NasmOperand *operands = instruction->operands;
    /* An address [reg + ...] made from an unchecked pointer. */
    for (size_t k = 0; k < count; k++) {
        if (operands[k].kind != NASM_OPERAND_MEMORY) {
            continue;
        }
        const NasmRegister *parts[] = { operands[k].memory.base, operands[k].memory.index };
        for (int p = 0; p < 2; p++) {
            if (parts[p] == nullptr) {
                continue;
            }
            Sites sites = sites_at(&state, (Place){ regset_family(parts[p]), (Str){ 0 } });
            if (parts[p]->bank != NASM_BANK_GPR || sites.count == 0) {
                continue;
            }
            mark_used(walk, sites);
            report_misuse(walk, i, sites, "o ponteiro devolvido por %.*s (pode ser NULL) e usado "
                                          "como endereco sem verificacao; teste-o (test rax, rax "
                                          "/ jz erro) antes de acessar a memoria");
            drop_sites(walk, &state, sites);
        }
    }
    if (str_equal(m, STR_LIT("test")) || str_equal(m, STR_LIT("cmp"))) {
        for (size_t k = 0; k < count; k++) {
            Place place;
            if (place_of(&operands[k], &place)) {
                Sites sites = sites_at(&state, place);
                if (sites.count > 0) {
                    mark_used(walk, sites);
                    drop_sites(walk, &state, sites);
                }
            }
        }
        return state;
    }
    Place destination;
    if (str_equal(m, STR_LIT("mov")) && count == 2 && place_of(&operands[0], &destination)) {
        Place source;
        Sites sites = place_of(&operands[1], &source) ? sites_at(&state, source) : (Sites){ 0 };
        if (sites.count > 0) {
            mark_used(walk, sites);
            set_place(&state, destination, sites);
        } else {
            remove_place(&state, destination);
        }
        return state;
    }
    /* Any other read uses the pointer; a write drops it. */
    Effects effects = effects_of(instruction);
    for (int r = 0; r < REG_FAMILY_COUNT; r++) {
        if (regset_has(effects.reads, r)) {
            Place place = { r, (Str){ 0 } };
            mark_used(walk, sites_at(&state, place));
            remove_place(&state, place);
        }
    }
    for (size_t k = 1; k < count; k++) {
        Place place;
        if (global_place(&operands[k], &place)) {
            mark_used(walk, sites_at(&state, place));
            remove_place(&state, place);
        }
    }
    for (int w = 0; w < effects.write_count; w++) {
        remove_place(&state, (Place){ effects.writes[w], (Str){ 0 } });
    }
    Place place;
    if (count > 0 && global_place(&operands[0], &place)) {
        remove_place(&state, place);
    }
    return state;
}

typedef struct {
    size_t statement;
    PointerState state;
} PointerItem;

static PointerState merge(Arena *arena, PointerState old, PointerState incoming) {
    PointerState merged = { arena_alloc(arena, (old.count + incoming.count + 1)
                                                   * sizeof(Holding)),
                            old.count };
    memcpy(merged.items, old.items, old.count * sizeof(Holding));
    for (size_t h = 0; h < incoming.count; h++) {
        Holding *existing = find_holding(&merged, incoming.items[h].place);
        if (existing != nullptr) {
            existing->sites = sites_union(arena, existing->sites, incoming.items[h].sites);
        } else {
            merged.items[merged.count++] = incoming.items[h];
        }
    }
    return merged;
}

static void check_function(const Resources *resources, const Function *function,
                           FindingList *findings) {
    const Program *program = resources->program;
    Arena *arena = resources->arena;
    size_t unit = function->unit;
    size_t count = program_unit(program, unit)->table->statements.count;
    Walk walk = {
        .resources = resources, .function = function, .unit = unit, .arena = arena,
        .created_name = arena_alloc(arena, count * sizeof(Str) + 1),
        .is_used = arena_alloc(arena, count + 1),
        .is_reported = arena_alloc(arena, count + 1),
        .findings = findings,
    };
    vec_init(&walk.created, arena, sizeof(size_t));
    PointerState *states = arena_alloc(arena, count * sizeof(PointerState) + 1);
    bool *has_state = arena_alloc(arena, count + 1);

    Vec work;                   /* PointerItem, first in, first out */
    vec_init(&work, arena, sizeof(PointerItem));
    *(PointerItem *)vec_push(&work) = (PointerItem){
        function->entry, { arena_alloc(arena, sizeof(Holding)), 0 },
    };
    for (size_t taken = 0; taken < work.count; taken++) {
        PointerItem item = *(PointerItem *)vec_at(&work, taken);
        size_t i = item.statement;
        PointerState state = item.state;
        if (has_state[i]) {
            PointerState merged = merge(arena, states[i], state);
            if (states_equal(merged, states[i])) {
                continue;
            }
            state = merged;
        }
        has_state[i] = true;
        states[i] = state;
        const NasmOperation *instruction = program_instruction(program, unit, i);
        PointerState after = step(&walk, i, instruction, copy_pointer_state(arena, state));
        size_t successors[2];
        int successor_count = flow_successors(program, function, unit, i, instruction,
                                              successors);
        for (int s = 0; s < successor_count; s++) {
            *(PointerItem *)vec_push(&work) = (PointerItem){ successors[s], after };
        }
    }
    for (size_t c = 0; c < walk.created.count; c++) {
        size_t site = *(size_t *)vec_at(&walk.created, c);
        if (walk.is_used[site] || walk.is_reported[site]) {
            continue;
        }
        Str name = walk.created_name[site];
        Str message = str_format(arena, "o ponteiro devolvido por %.*s e descartado: rax nunca e "
                                        "lido; guarde-o, teste-o e libere-o quando nao for mais "
                                        "usado",
                                 STR_PRINT(name));
        Finding *finding = program_finding(program, "RES001", unit, site, message, function);
        finding->subject = name;
        finding_list_add(findings, finding);
    }
}

FindingList resources_check(const Program *program, const Prototypes *prototypes) {
    Resources resources = { program, prototypes, program->arena };
    FindingList findings;
    finding_list_init(&findings, program->arena);
    check_unreleased(&resources, &findings);
    FindingList unchecked;
    finding_list_init(&unchecked, program->arena);
    for (size_t f = 0; f < program->functions.count; f++) {
        const Function *function = *(Function **)vec_at(&program->functions, f);
        if (function->entry != PROGRAM_NONE) {
            check_function(&resources, function, &unchecked);
        }
    }
    /* The two lists are concatenated, as the Python version returned them: a RES001 is not
       dropped for a RES002 at the same place. */
    for (size_t i = 0; i < unchecked.items.count; i++) {
        *(Finding **)vec_push(&findings.items) = *(Finding **)vec_at(&unchecked.items, i);
    }
    return findings;
}
