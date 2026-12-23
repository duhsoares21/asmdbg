/*
 * server/timeflow_x64_facts.c — the static facts of an x86-64 recording (phase FX3c): what
 * each instruction of the project's code may do with its variables (analysis/facts.h), placed
 * at the instruction's address in the instrumented executable. A x B needs them to tell a
 * difference that can do harm from one that cannot. See timeflow.h.
 *
 * The program was built by `asmdbg timeflow build ROOT` into ROOT/build-timeflow, so the
 * project is the one at ROOT (its asmdbg.toml, or what the folder shows). The analysis reads
 * the project's units as they are now, like the DOS recording does at flow_start; the facts
 * are then kept in the recording and in its file.
 *
 * Statements and instructions meet by source place: the .tfmap of the executable gives the
 * file and line (the site: a macro's lines count as the line that called it) of every
 * instruction the instrumentation saw, and the analysis gives the same for its statements.
 * A place with several instructions (a macro call) pairs them in order, and only when one
 * unit has that place and both sides count the same instructions there; anything else is
 * left without facts rather than guessed.
 *
 * C units (phase FX4a) are read from the recording build itself: tf-gcc wrote each one as
 * NASM text next to its object (OBJECT.tf.nasm, toolchain/timeflow_build.h), with every
 * instruction under its C line, and those texts join the project's NASM units in one
 * program, so the facts follow values across C and asm alike.
 */
#include "server/timeflow.h"

#include "analysis/facts.h"
#include "analysis/program.h"
#include "base/file.h"
#include "base/map.h"
#include "nasm/preprocess.h"
#include "nasm/symbols.h"
#include "nasm/unit.h"
#include "server/autodetect.h"
#include "server/workspace.h"

constexpr int MAX_LEVELS = 8;

Str timeflow_x64_project_root(Str program) {
    Str folder = file_folder_of(program);
    for (int level = 0; level < MAX_LEVELS && folder.length > 0; level++) {
        if (str_equal(file_name_of(folder), STR_LIT("build-timeflow"))) {
            return file_folder_of(folder);
        }
        Str up = file_folder_of(folder);
        if (up.length >= folder.length) {
            break;
        }
        folder = up;
    }
    return (Str){ 0 };
}

static bool load_project(Arena *arena, Str root, Project *project) {
    AutodetectResult found;
    Error ignored;
    if (!autodetect_folder(arena, root, &found, &ignored)) {
        return false;
    }
    if (found.config.length == 0) {
        *project = found.project;
        return true;
    }
    return project_load(arena, found.config, found.root, project, &ignored);
}

bool timeflow_project_c_units(Arena *arena, Str root, Vec *units) {
    Project project;
    if (!load_project(arena, root, &project)) {
        return false;
    }
    vec_init(units, arena, sizeof(Str));
    for (size_t i = 0; i < project.c_sources.count; i++) {
        Str source = *(Str *)vec_at(&project.c_sources, i);
        source = file_is_absolute(source) ? source : file_join(arena, project.root, source);
        *(Str *)vec_push(units) = file_full_path(arena, source);
    }
    return true;
}

/* The OBJECT.tf.nasm files under `folder` (the C units of the recording build). */
static void find_c_units(Arena *arena, Str folder, int depth, Vec *found) {
    Vec entries = file_list_folder(arena, folder);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        Str path = file_join(arena, folder, entry->name);
        if (entry->is_folder && depth < MAX_LEVELS) {
            find_c_units(arena, path, depth + 1, found);
        } else if (!entry->is_folder && str_ends_with(entry->name, STR_LIT(".tf.nasm"))) {
            *(Str *)vec_push(found) = path;
        }
    }
}

/* The project's NASM units and the C units of the build in `folder`, as one program. A C
   unit that cannot be read is left out (its instructions get no facts). */
static bool load_program(Arena *arena, const Project *project, Str nasm, Str folder,
                         Program *program) {
    NasmProjectSources sources = project_sources(project, nasm);
    Vec units;
    Error ignored;
    if (!nasm_load_units(arena, &sources, &units, &ignored)) {
        return false;
    }
    Vec tables;
    vec_init(&tables, arena, sizeof(NasmSymbolTable));
    for (size_t u = 0; u < units.count; u++) {
        if (!nasm_load_unit(arena, vec_at(&units, u), vec_push(&tables), &ignored)) {
            return false;
        }
    }
    Vec c_units;
    vec_init(&c_units, arena, sizeof(Str));
    find_c_units(arena, folder, 0, &c_units);
    for (size_t i = 0; i < c_units.count; i++) {
        NasmUnit *unit = arena_alloc(arena, sizeof *unit);
        nasm_unit_init(unit, arena);
        unit->source = *(Str *)vec_at(&c_units, i);
        unit->cwd = file_folder_of(unit->source);
        unit->format = STR_LIT("win64");
        unit->nasm = nasm;
        if (!nasm_load_unit(arena, unit, vec_push(&tables), &ignored)) {
            tables.count -= 1;
        }
    }
    program_init(program, arena, project, &tables);
    return true;
}

static Str place_key(Arena *arena, Str file, int line) {
    return str_format(arena, "%.*s:%d", STR_PRINT(str_lower(arena, file_full_path(arena, file))),
                      line);
}

/* The instructions of one source place, on both sides. */
typedef struct {
    size_t unit;
    bool is_shared;             /* more than one unit has instructions here */
    Vec statements;             /* size_t, in source order */
    Vec rvas;                   /* uint32_t, in the executable's order */
} Place;

/* "unit:statement" -> RVA of the instruction, for every place that pairs one to one. */
static Map instruction_rvas(Arena *arena, const Program *program, const TfxMap *map) {
    Map places;
    map_init(&places, arena);
    for (size_t u = 0; u < program->units.count; u++) {
        const ProgramUnit *unit = program_unit(program, u);
        for (size_t s = 0; s < unit->sections.count; s++) {
            const ProgramSection *section = vec_at(&unit->sections, s);
            for (size_t i = 0; i < section->statements.count; i++) {
                size_t statement = *(size_t *)vec_at(&section->statements, i);
                if (program_instruction(program, u, statement) == nullptr) {
                    continue;
                }
                NasmPosition site = program_site(program, u, statement);
                Str key = place_key(arena, site.file, site.line);
                Place *place = map_get(&places, key);
                if (place == nullptr) {
                    place = arena_alloc(arena, sizeof *place);
                    place->unit = u;
                    vec_init(&place->statements, arena, sizeof(size_t));
                    vec_init(&place->rvas, arena, sizeof(uint32_t));
                    map_put(&places, key, place);
                }
                place->is_shared = place->is_shared || place->unit != u;
                *(size_t *)vec_push(&place->statements) = statement;
            }
        }
    }
    for (size_t i = 0; i < map->instructions.count; i++) {
        const TfxInstruction *instruction = vec_at(&map->instructions, i);
        if (instruction->file >= map->files.count) {
            continue;
        }
        Str file = *(Str *)vec_at(&map->files, instruction->file);
        Place *place = map_get(&places, place_key(arena, file, instruction->line));
        if (place != nullptr) {
            *(uint32_t *)vec_push(&place->rvas) = instruction->rva;
        }
    }
    Map rvas;
    map_init(&rvas, arena);
    for (size_t i = 0; i < places.entries.count; i++) {
        const Place *place = ((const MapEntry *)vec_at(&places.entries, i))->value;
        if (place->is_shared || place->statements.count != place->rvas.count) {
            continue;
        }
        for (size_t k = 0; k < place->statements.count; k++) {
            Str key = str_format(arena, "%zu:%zu", place->unit,
                                 *(size_t *)vec_at(&place->statements, k));
            map_put(&rvas, key, vec_at(&place->rvas, k));
        }
    }
    return rvas;
}

Vec timeflow_x64_facts(Server *server, Arena *arena, const TfxMap *map) {
    Vec facts;
    vec_init(&facts, arena, sizeof(TimeflowX64Fact));
    Str root = timeflow_x64_project_root(map->program);
    if (root.length == 0) {
        return facts;
    }
    Arena scratch;
    arena_init(&scratch, 1024 * 1024);
    Project project;
    Program program;
    if (!load_project(&scratch, root, &project)
        || !load_program(&scratch, &project, workspace_toolchain_nasm(server, &scratch),
                         file_folder_of(map->program), &program)) {
        arena_free(&scratch);
        return facts;
    }
    Map rvas = instruction_rvas(&scratch, &program, map);
    Vec found = facts_collect(&scratch, &program);
    for (size_t i = 0; i < found.count; i++) {
        const StaticFact *fact = vec_at(&found, i);
        const uint32_t *rva = map_get(&rvas, str_format(&scratch, "%zu:%zu", fact->unit,
                                                        fact->statement));
        if (rva == nullptr) {
            continue;
        }
        const NasmSymbolTable *table = program_unit(&program, fact->unit)->table;
        Str source = table->preprocessed != nullptr ? table->preprocessed->unit->source
                                                    : (Str){ 0 };
        if (str_ends_with(source, STR_LIT(".tf.nasm"))) {
            /* a C unit: named after its C source, as the reader names the object's symbols */
            source = program_site(&program, fact->unit, fact->statement).file;
        }
        Str callee = (fact->flags & FACT_PASSED) != 0 ? fact->callee : (Str){ 0 };
        *(TimeflowX64Fact *)vec_push(&facts) = (TimeflowX64Fact){
            .rva = *rva,
            .symbol = str_copy(arena, fact->symbol),
            .in_unit = tfx_unit_name(arena, fact->symbol, source),
            .flags = fact->flags,
            .callee = str_copy(arena, callee),
        };
    }
    arena_free(&scratch);
    return facts;
}

void timeflow_x64_add_facts(TfInfo *info, const Vec *facts, const TfxMap *map,
                            uint64_t image_base) {
    Map calls;                  /* RVA of a call already added as a hidden writer */
    map_init(&calls, info->arena);
    for (size_t i = 0; i < facts->count; i++) {
        const TimeflowX64Fact *fact = vec_at(facts, i);
        Str name = tf_info_symbol(info, fact->symbol) != nullptr ? fact->symbol : fact->in_unit;
        if (tf_info_symbol(info, name) == nullptr) {
            continue;
        }
        tf_info_add_fact(info, image_base + fact->rva, name, fact->flags);
        Str key = str_format(info->arena, "%u", fact->rva);
        if (fact->callee.length > 0 && map_get(&calls, key) == nullptr) {
            map_put(&calls, key, (void *)1);
            /* "wrapper \u2192 SDL_PollEvent": the DLL is the last one's */
            Str last = fact->callee;
            for (size_t at = last.length; at > 0; at--) {
                if (last.data[at - 1] == ' ') {
                    last = str_slice(last, at, last.length);
                    break;
                }
            }
            tf_info_add_hidden(info, image_base + fact->rva, TF_HIDDEN_CALL, fact->callee,
                               tfx_map_import_library(map, last));
        }
    }
    for (size_t i = 0; i < map->instructions.count; i++) {
        const TfxInstruction *instruction = vec_at(&map->instructions, i);
        if ((instruction->flags & TFX_INSTRUCTION_UNSEEN) != 0) {
            tf_info_add_hidden(info, image_base + instruction->rva, TF_HIDDEN_UNSEEN,
                               (Str){ 0 }, (Str){ 0 });
        }
    }
    tf_info_finish(info);
}
