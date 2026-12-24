/*
 * analysis/check.c — runs the families in the order the report was designed around and
 * joins their findings. Each family drops its own duplicates; two families may report the
 * same place, and both findings stay.
 */
#include "analysis/check.h"

#include "analysis/cfg.h"
#include "analysis/dos.h"
#include "analysis/flow.h"
#include "analysis/hygiene.h"
#include "analysis/liveness.h"
#include "analysis/loop_counter.h"
#include "analysis/memory.h"
#include "analysis/program.h"
#include "analysis/resources.h"
#include "analysis/sections.h"
#include "analysis/stack.h"
#include "analysis/suppress.h"
#include "analysis/values.h"

static void append(Vec *findings, const FindingList *family) {
    for (size_t i = 0; i < family->items.count; i++) {
        *(Finding **)vec_push(findings) = *(Finding **)vec_at(&family->items, i);
    }
}

static void collect_dos(const Program *program, const Prototypes *prototypes, Vec *findings) {
    FindingList dos = dos_check(program, program->project->target == PROJECT_DOS_EXE);
    FindingList hygiene = hygiene_check(program, prototypes);
    FindingList sections = sections_check(program);
    FindingList loop_counters = loop_counter_check(program);
    append(findings, &dos);
    append(findings, &hygiene);
    append(findings, &loop_counters);
    for (size_t i = 0; i < sections.items.count; i++) {
        Finding *finding = *(Finding **)vec_at(&sections.items, i);
        if (str_equal(str_from_cstr(finding->rule->id), STR_LIT("BLD001"))) {
            *(Finding **)vec_push(findings) = finding;
        }
    }
}

static void collect_x86_64(const Program *program, const Prototypes *prototypes,
                           const CCompiler *c_compiler, Vec *findings) {
    FindingList families[] = {
        stack_check(program),
        flow_check_flags(program),
        flow_check_decided_branches(program),
        flow_check_direction_flag(program),
        cfg_check(program),
        values_check(program, prototypes),
        liveness_check(program, prototypes),
        resources_check(program, prototypes),
        memory_check(program),
        loop_counter_check(program),
        hygiene_check(program, prototypes),
        sections_check(program),
        c_compiler_check(program->arena, program->project, c_compiler),
    };
    for (size_t f = 0; f < sizeof families / sizeof families[0]; f++) {
        append(findings, &families[f]);
    }
}

bool check_project(Arena *arena, const Project *project, Str toolchain_nasm,
                   const CCompiler *c_compiler, bool keep_suppressed, Vec *findings,
                   Error *error) {
    Program program;
    if (!program_load(&program, arena, project, toolchain_nasm, error)
        || !suppress_validate(project, error)) {
        return false;
    }
    Prototypes prototypes;
    values_load_prototypes(&program, &prototypes);
    Vec all;
    vec_init(&all, arena, sizeof(Finding *));
    if (project_is_dos(project)) {
        collect_dos(&program, &prototypes, &all);
    } else if (program.units.count == 0) {
        /* Only C (phase C9): the asm rules have nothing to read, and HYG008 would call every
           C function nobody calls a wrapper; gcc judges the C. */
        FindingList c_findings = c_compiler_check(arena, project, c_compiler);
        append(&all, &c_findings);
    } else {
        collect_x86_64(&program, &prototypes, c_compiler, &all);
    }
    vec_init(findings, arena, sizeof(Finding *));
    for (size_t i = 0; i < all.count; i++) {
        Finding *finding = *(Finding **)vec_at(&all, i);
        finding->suppressed = suppress_key_for(project, finding);
        if (keep_suppressed || finding->suppressed.length == 0) {
            *(Finding **)vec_push(findings) = finding;
        }
    }
    finding_sort(findings);
    return true;
}
