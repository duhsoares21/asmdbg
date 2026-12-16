/*
 * tests/analysis_tool.c — the C analysis for tests/test_core_analysis.py, which builds the
 * same output from the Python analysis and compares the two.
 *
 *     analysis_tool catalog              the rules, as JSON
 *     analysis_tool project FILE         FILE is JSON {settings, root}: the Project read
 *                                        from it, as JSON
 *     analysis_tool report FORMAT FILE   FILE is a JSON list of findings (the protocol's
 *                                        form): the report in FORMAT (text, json, sarif)
 *     analysis_tool rules FAMILY FILE    FILE as for program: the findings of one family of
 *                                        rules (stack, flags, decided_branches,
 *                                        direction_flag, cfg, values,
 *                                        liveness, memory,
 *                                        resources, hygiene, sections, dos), in
 *                                        the order they were found
 *     analysis_tool prototypes FILE      FILE is JSON {sources, include_dirs, wanted, llp64}:
 *                                        the prototypes read, as JSON
 *     analysis_tool program FILE         FILE is JSON {settings, root, nasm}: the program's
 *                                        functions and, for each code statement, its owner,
 *                                        neighbors, target, register effects and accesses
 *     analysis_tool check FILE           FILE is JSON {settings, root, nasm, keep_suppressed}:
 *                                        the whole analysis, each finding with the key of
 *                                        [suppress] that caught it (or null)
 *
 * Output is UTF-8 with '\n' line ends. On failure the message goes to stdout and the exit
 * code is 1, so the test can show it.
 */
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>

#include "analysis/catalog.h"
#include "analysis/check.h"
#include "analysis/access.h"
#include "analysis/cfg.h"
#include "analysis/effects.h"
#include "analysis/dos.h"
#include "analysis/flow.h"
#include "analysis/hygiene.h"
#include "analysis/liveness.h"
#include "analysis/memory.h"
#include "analysis/resources.h"
#include "analysis/sections.h"
#include "analysis/program.h"
#include "analysis/project.h"
#include "analysis/report.h"
#include "analysis/stack.h"
#include "analysis/values.h"
#include "analysis/prototypes.h"
#include "base/file.h"
#include "base/json.h"

static void print_str(Str text) {
    fwrite(text.data, 1, text.length, stdout);
}

static void print_value(Arena *arena, const Value *value) {
    StrBuilder builder;
    str_builder_init(&builder, arena);
    json_write(&builder, value, 1);
    print_str(str_builder_result(&builder));
    putchar('\n');
}

/* ------------------------------------------------------------------ catalog */

static int dump_catalog(Arena *arena) {
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < catalog_count(); i++) {
        const CatalogRule *rule = catalog_rule(i);
        Value *entry = value_new_array(arena);
        value_array_push(entry, value_new_string(arena, str_from_cstr(rule->id)));
        value_array_push(entry, value_new_string(arena, str_from_cstr(rule->title)));
        value_array_push(entry, value_new_string(arena, catalog_severity_name(rule->severity)));
        value_array_push(entry, value_new_string(arena, str_from_cstr(rule->phase)));
        value_array_push(entry, value_new_string(arena, str_from_cstr(rule->hint)));
        value_array_push(list, entry);
    }
    print_value(arena, list);
    return 0;
}

/* ------------------------------------------------------------------ project */

static Value *strings_value(Arena *arena, const Vec *strings) {
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < strings->count; i++) {
        value_array_push(list, value_new_string(arena, *(Str *)vec_at(strings, i)));
    }
    return list;
}

static Value *suppressions_value(Arena *arena, const Vec *entries) {
    Value *object = value_new_object(arena);
    for (size_t i = 0; i < entries->count; i++) {
        const ProjectSuppression *entry = vec_at(entries, i);
        value_object_set(object, entry->key, value_new_string(arena, entry->ids));
    }
    return object;
}

static void set_string(Arena *arena, Value *object, const char *key, Str text) {
    value_object_set(object, str_from_cstr(key), value_new_string(arena, text));
}

static void set_strings(Arena *arena, Value *object, const char *key, const Vec *strings) {
    value_object_set(object, str_from_cstr(key), strings_value(arena, strings));
}

static Value *project_value(Arena *arena, const Project *project) {
    static const char *const targets[] = { "", "com", "exe" };
    Value *object = value_new_object(arena);
    set_string(arena, object, "root", project->root);
    set_string(arena, object, "build_dir", project->build_dir);
    set_strings(arena, object, "sources", &project->sources);
    set_strings(arena, object, "defines", &project->defines);
    set_strings(arena, object, "include_dirs", &project->include_dirs);
    set_strings(arena, object, "entry_points", &project->entry_points);
    set_string(arena, object, "default_abi", str_from_cstr(project->default_abi->name));
    set_string(arena, object, "internal_abi", str_from_cstr(project->internal_abi->name));
    Value *rules = value_new_array(arena);
    for (size_t i = 0; i < project->abi_rules.count; i++) {
        const ProjectAbiRule *rule = vec_at(&project->abi_rules, i);
        Value *pair = value_new_array(arena);
        value_array_push(pair, value_new_string(arena, rule->pattern));
        value_array_push(pair, value_new_string(arena, str_from_cstr(rule->abi->name)));
        value_array_push(rules, pair);
    }
    value_object_set(object, STR_LIT("abi_rules"), rules);
    set_strings(arena, object, "c_sources", &project->c_sources);
    set_strings(arena, object, "c_include_dirs", &project->c_include_dirs);
    set_strings(arena, object, "known_externs", &project->known_externs);
    Value *types = value_new_object(arena);
    for (size_t i = 0; i < project->types.count; i++) {
        const ProjectType *type = vec_at(&project->types, i);
        value_object_set(types, type->symbol, value_new_string(arena, type->type));
    }
    value_object_set(object, STR_LIT("types"), types);
    value_object_set(object, STR_LIT("suppress"), suppressions_value(arena, &project->suppress));
    value_object_set(object, STR_LIT("suppress_config"),
                     suppressions_value(arena, &project->suppress_config));
    value_object_set(object, STR_LIT("suppress_local"),
                     suppressions_value(arena, &project->suppress_local));
    set_string(arena, object, "format", project->format);
    set_string(arena, object, "nasm_format", project_nasm_format(project));
    set_string(arena, object, "nasm", project->nasm);
    set_strings(arena, object, "nasm_flags", &project->nasm_flags);
    set_string(arena, object, "cwd", project->cwd);
    set_string(arena, object, "program", project->program);
    set_strings(arena, object, "args", &project->args);
    set_string(arena, object, "workdir", project->workdir);
    set_string(arena, object, "build_type", project->build_type);
    set_string(arena, object, "target", str_from_cstr(targets[project->target]));
    set_string(arena, object, "output", project->output);
    return object;
}

static int dump_project(Arena *arena, const Value *input) {
    Project project;
    Error error;
    Str root = value_object_get(input, STR_LIT("root"))->string;
    if (!project_from_value(arena, value_object_get(input, STR_LIT("settings")), root, &project,
                            &error)) {
        printf("error: %s\n", error.message);
        return 1;
    }
    print_value(arena, project_value(arena, &project));
    return 0;
}

/* ------------------------------------------------------------------ report */

static FindingLocation location_of(const Value *object) {
    return (FindingLocation){
        .file = value_object_get(object, STR_LIT("file"))->string,
        .line = (int)value_object_get(object, STR_LIT("line"))->integer,
    };
}

/* A text member that may be null. */
static Str optional(const Value *object, const char *key) {
    const Value *value = value_object_get(object, str_from_cstr(key));
    return value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

static Finding *finding_from_value(Arena *arena, const Value *object) {
    Str id = value_object_get(object, STR_LIT("id"))->string;
    Finding *finding = finding_new(arena, str_to_cstr(arena, id),
                                   location_of(value_object_get(object, STR_LIT("location"))),
                                   value_object_get(object, STR_LIT("message"))->string,
                                   optional(object, "function"));
    finding->subject = optional(object, "subject");
    const Value *chain = value_object_get(object, STR_LIT("chain"));
    for (size_t i = 0; i < chain->items.count; i++) {
        *(Str *)vec_push(&finding->chain) = value_array_at(chain, i)->string;
    }
    const Value *origin = value_object_get(object, STR_LIT("origin"));
    if (origin->kind == VALUE_OBJECT) {
        finding->has_origin = true;
        finding->origin = location_of(origin);
    }
    const Value *related = value_object_get(object, STR_LIT("related"));
    for (size_t i = 0; i < related->items.count; i++) {
        *(FindingLocation *)vec_push(&finding->related) = location_of(value_array_at(related, i));
    }
    return finding;
}

static int print_report(Arena *arena, const char *format, const Value *input) {
    Vec findings;
    vec_init(&findings, arena, sizeof(Finding *));
    for (size_t i = 0; i < input->items.count; i++) {
        *(Finding **)vec_push(&findings) = finding_from_value(arena, value_array_at(input, i));
    }
    Str version = STR_LIT("0.0.0");
    if (strcmp(format, "text") == 0) {
        print_str(report_text(arena, &findings));
    } else if (strcmp(format, "json") == 0) {
        print_str(report_json(arena, &findings, version));
    } else {
        print_str(report_sarif(arena, &findings, version));
    }
    return 0;
}

/* ------------------------------------------------------------------ prototypes */

static Value *type_value(Arena *arena, CType type) {
    Value *list = value_new_array(arena);
    value_array_push(list, value_new_string(arena, ctype_text(arena, type)));
    value_array_push(list, value_new_string(arena, ctype_kind_name(type.kind)));
    value_array_push(list, type.bits > 0 ? value_new_integer(arena, type.bits)
                                         : value_new_null(arena));
    return list;
}

static Value *texts_value(Arena *arena, const Map *map) {
    Value *object = value_new_object(arena);
    for (size_t i = 0; i < map->entries.count; i++) {
        const MapEntry *entry = vec_at(&map->entries, i);
        value_object_set(object, entry->key, value_new_string(arena, *(Str *)entry->value));
    }
    return object;
}

static Value *function_value(Arena *arena, const CFunction *function) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("result"), type_value(arena, function->result));
    Value *parameters = value_new_array(arena);
    for (size_t i = 0; i < function->parameters.count; i++) {
        const CParameter *parameter = vec_at(&function->parameters, i);
        Value *pair = value_new_array(arena);
        value_array_push(pair, value_new_string(arena, parameter->name));
        value_array_push(pair, type_value(arena, parameter->type));
        value_array_push(parameters, pair);
    }
    value_object_set(object, STR_LIT("parameters"), parameters);
    value_object_set(object, STR_LIT("variadic"), value_new_bool(arena, function->is_variadic));
    value_object_set(object, STR_LIT("defined"), value_new_bool(arena, function->is_defined));
    value_object_set(object, STR_LIT("file"), value_new_string(arena, function->file));
    value_object_set(object, STR_LIT("line"), value_new_integer(arena, function->line));
    value_object_set(object, STR_LIT("sysv"),
                     value_new_bool(arena, function->has_sysv_attribute));
    return object;
}

static Vec strings_of(Arena *arena, const Value *list) {
    Vec strings;
    vec_init(&strings, arena, sizeof(Str));
    for (size_t i = 0; i < list->items.count; i++) {
        *(Str *)vec_push(&strings) = value_array_at(list, i)->string;
    }
    return strings;
}

static int dump_prototypes(Arena *arena, const Value *input) {
    Prototypes prototypes;
    prototypes_init(&prototypes, arena, value_object_get(input, STR_LIT("llp64"))->boolean);
    Vec sources = strings_of(arena, value_object_get(input, STR_LIT("sources")));
    Vec include_dirs = strings_of(arena, value_object_get(input, STR_LIT("include_dirs")));
    Vec wanted = strings_of(arena, value_object_get(input, STR_LIT("wanted")));
    prototypes_load(&prototypes, &sources, &include_dirs, &wanted);

    Value *functions = value_new_object(arena);
    for (size_t i = 0; i < prototypes.functions.entries.count; i++) {
        const MapEntry *entry = vec_at(&prototypes.functions.entries, i);
        value_object_set(functions, entry->key, function_value(arena, entry->value));
    }
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("functions"), functions);
    value_object_set(object, STR_LIT("typedefs"), texts_value(arena, &prototypes.typedefs));
    value_object_set(object, STR_LIT("defines"), texts_value(arena, &prototypes.defines));
    value_object_set(object, STR_LIT("variables"), texts_value(arena, &prototypes.variables));
    print_value(arena, object);
    return 0;
}

/* ------------------------------------------------------------------ program */

static Value *index_value(Arena *arena, size_t index) {
    return index == PROGRAM_NONE ? value_new_null(arena) : value_new_integer(arena, (int64_t)index);
}

static Value *registers_value(Arena *arena, RegSet set) {
    Value *list = value_new_array(arena);
    for (int position = 0; position < REG_FAMILY_COUNT; position++) {
        int family = regset_by_name(position);
        if (regset_has(set, family)) {
            value_array_push(list, value_new_string(arena, regset_name(family)));
        }
    }
    return list;
}

static Value *function_summary(Arena *arena, const Program *program, const Function *function) {
    static const char *const reasons[] = { "call", "global", "entry", "orphan" };
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("unit"), value_new_integer(arena, (int64_t)function->unit));
    value_object_set(object, STR_LIT("name"), value_new_string(arena, function->name));
    value_object_set(object, STR_LIT("label"), index_value(arena, function->label));
    value_object_set(object, STR_LIT("entry"), index_value(arena, function->entry));
    FindingLocation place = program_location(program, function->site);
    value_object_set(object, STR_LIT("file"), value_new_string(arena, place.file));
    value_object_set(object, STR_LIT("line"), value_new_integer(arena, place.line));
    Value *list = value_new_array(arena);
    for (int bit = 0; bit < 4; bit++) {
        if (function->reasons & (1 << bit)) {
            value_array_push(list, value_new_string(arena, str_from_cstr(reasons[bit])));
        }
    }
    value_object_set(object, STR_LIT("reasons"), list);
    return object;
}

static Value *instruction_details(Arena *arena, const Program *program, size_t unit, size_t i,
                                  const NasmOperation *op) {
    static const char *const kinds[] = { "function", "label", "external", "indirect" };
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("next"),
                     index_value(arena, program_next_instruction(program, unit, i)));
    value_object_set(object, STR_LIT("previous"),
                     index_value(arena, program_previous_instruction(program, unit, i)));
    Target target = program_target(program, unit, op);
    Value *target_value = value_new_array(arena);
    value_array_push(target_value, value_new_string(arena, str_from_cstr(kinds[target.kind])));
    value_array_push(target_value, target.name.length > 0 ? value_new_string(arena, target.name)
                                                          : value_new_null(arena));
    value_array_push(target_value, index_value(arena, target.unit));
    value_array_push(target_value, index_value(arena, target.statement));
    value_object_set(object, STR_LIT("target"), target_value);

    Effects effects = effects_of(op);
    Value *writes = value_new_array(arena);
    for (int w = 0; w < effects.write_count; w++) {
        value_array_push(writes, value_new_string(arena, regset_name(effects.writes[w])));
    }
    value_object_set(object, STR_LIT("reads"), registers_value(arena, effects.reads));
    value_object_set(object, STR_LIT("writes"), writes);
    value_object_set(object, STR_LIT("partial"), registers_value(arena, effects.partial));

    Value *accesses = value_new_array(arena);
    for (size_t k = 0; k < op->operand_count; k++) {
        if (op->operands[k].kind != NASM_OPERAND_MEMORY) {
            continue;
        }
        Value *access = value_new_array(arena);
        int width = access_width(op, &op->operands[k]);
        value_array_push(access, value_new_integer(arena, (int64_t)k));
        value_array_push(access, width > 0 ? value_new_integer(arena, width)
                                           : value_new_null(arena));
        value_array_push(access, value_new_bool(arena, access_writes_memory(op, k)));
        value_array_push(accesses, access);
    }
    value_object_set(object, STR_LIT("accesses"), accesses);
    int alignment = access_simd_alignment(op);
    value_object_set(object, STR_LIT("simd"), alignment > 0 ? value_new_integer(arena, alignment)
                                                             : value_new_null(arena));
    return object;
}

static Value *unit_details(Arena *arena, const Program *program, size_t unit) {
    const ProgramUnit *view = program_unit(program, unit);
    Value *sections = value_new_array(arena);
    Value *statements = value_new_object(arena);
    for (size_t s = 0; s < view->sections.count; s++) {
        const ProgramSection *section = vec_at(&view->sections, s);
        Value *order = value_new_array(arena);
        for (size_t k = 0; k < section->statements.count; k++) {
            size_t i = *(size_t *)vec_at(&section->statements, k);
            value_array_push(order, value_new_integer(arena, (int64_t)i));
            Value *object = value_new_object(arena);
            const Function *owner = program_owner(program, unit, i);
            value_object_set(object, STR_LIT("owner"), owner != nullptr
                             ? value_new_string(arena, owner->name) : value_new_null(arena));
            value_object_set(object, STR_LIT("first"),
                             index_value(arena, program_first_instruction_from(program, unit, i)));
            value_object_set(object, STR_LIT("jump_target"),
                             value_new_bool(arena, view->is_jump_target[i]));
            const NasmOperation *op = program_instruction(program, unit, i);
            if (op != nullptr) {
                value_object_set(object, STR_LIT("instruction"),
                                 instruction_details(arena, program, unit, i, op));
            }
            value_object_set(statements, str_format(arena, "%zu", i), object);
        }
        Value *pair = value_new_array(arena);
        value_array_push(pair, value_new_string(arena, section->name));
        value_array_push(pair, order);
        value_array_push(sections, pair);
    }
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("sections"), sections);
    value_object_set(object, STR_LIT("statements"), statements);
    return object;
}

static int dump_program(Arena *arena, const Value *input) {
    Project project;
    Program program;
    Error error;
    Str root = value_object_get(input, STR_LIT("root"))->string;
    Str nasm = value_object_get(input, STR_LIT("nasm"))->string;
    if (!project_from_value(arena, value_object_get(input, STR_LIT("settings")), root, &project,
                            &error)
        || !program_load(&program, arena, &project, nasm, &error)) {
        printf("error: %s\n", error.message);
        return 1;
    }
    Value *functions = value_new_array(arena);
    for (size_t f = 0; f < program.functions.count; f++) {
        value_array_push(functions, function_summary(arena, &program,
                                                     *(Function **)vec_at(&program.functions, f)));
    }
    Value *units = value_new_array(arena);
    for (size_t u = 0; u < program.units.count; u++) {
        value_array_push(units, unit_details(arena, &program, u));
    }
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("functions"), functions);
    value_object_set(object, STR_LIT("units"), units);
    print_value(arena, object);
    return 0;
}

/* ------------------------------------------------------------------ rules */

static int dump_rules(Arena *arena, const char *family, const Value *input) {
    Project project;
    Program program;
    Error error;
    Str root = value_object_get(input, STR_LIT("root"))->string;
    Str nasm = value_object_get(input, STR_LIT("nasm"))->string;
    if (!project_from_value(arena, value_object_get(input, STR_LIT("settings")), root, &project,
                            &error)
        || !program_load(&program, arena, &project, nasm, &error)) {
        printf("error: %s\n", error.message);
        return 1;
    }
    FindingList findings;
    if (strcmp(family, "stack") == 0) {
        findings = stack_check(&program);
    } else if (strcmp(family, "flags") == 0) {
        findings = flow_check_flags(&program);
    } else if (strcmp(family, "decided_branches") == 0) {
        findings = flow_check_decided_branches(&program);
    } else if (strcmp(family, "direction_flag") == 0) {
        findings = flow_check_direction_flag(&program);
    } else if (strcmp(family, "cfg") == 0) {
        findings = cfg_check(&program);
    } else if (strcmp(family, "values") == 0) {
        Prototypes prototypes;
        values_load_prototypes(&program, &prototypes);
        findings = values_check(&program, &prototypes);
    } else if (strcmp(family, "resources") == 0) {
        Prototypes prototypes;
        values_load_prototypes(&program, &prototypes);
        findings = resources_check(&program, &prototypes);
    } else if (strcmp(family, "hygiene") == 0) {
        Prototypes prototypes;
        values_load_prototypes(&program, &prototypes);
        findings = hygiene_check(&program, &prototypes);
    } else if (strcmp(family, "sections") == 0) {
        findings = sections_check(&program);
    } else if (strcmp(family, "dos") == 0) {
        findings = dos_check(&program, program.project->target == PROJECT_DOS_EXE);
    } else if (strcmp(family, "memory") == 0) {
        findings = memory_check(&program);
    } else if (strcmp(family, "liveness") == 0) {
        Prototypes prototypes;
        values_load_prototypes(&program, &prototypes);
        findings = liveness_check(&program, &prototypes);
    } else {
        fprintf(stderr, "unknown family: %s\n", family);
        return 2;
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < findings.items.count; i++) {
        const Finding *finding = *(Finding **)vec_at(&findings.items, i);
        value_array_push(list, report_finding_value(arena, finding));
    }
    print_value(arena, list);
    return 0;
}

/* ------------------------------------------------------------------ check */

static int dump_check(Arena *arena, const Value *input) {
    Project project;
    Vec findings;
    Error error;
    Str root = value_object_get(input, STR_LIT("root"))->string;
    Str nasm = value_object_get(input, STR_LIT("nasm"))->string;
    bool keep_suppressed = value_object_get(input, STR_LIT("keep_suppressed"))->boolean;
    if (!project_from_value(arena, value_object_get(input, STR_LIT("settings")), root, &project,
                            &error)
        || !check_project(arena, &project, nasm, nullptr, keep_suppressed, &findings, &error)) {
        printf("error: %s\n", error.message);
        return 1;
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < findings.count; i++) {
        const Finding *finding = *(Finding **)vec_at(&findings, i);
        Value *value = report_finding_value(arena, finding);
        value_object_set(value, STR_LIT("suppressed"),
                         finding->suppressed.length > 0
                             ? value_new_string(arena, finding->suppressed)
                             : value_new_null(arena));
        value_array_push(list, value);
    }
    print_value(arena, list);
    return 0;
}

/* ------------------------------------------------------------------ main */

static bool read_json(Arena *arena, const char *path, Value **value) {
    Error error;
    Str text;
    if (!file_read_all(arena, str_from_cstr(path), &text, &error)
        || !json_parse(arena, text, value, &error)) {
        printf("error: %s\n", error.message);
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    _setmode(_fileno(stdout), _O_BINARY);
    Arena arena;
    arena_init(&arena, 1024 * 1024);
    Value *input = nullptr;
    int status = 2;
    if (argc == 2 && strcmp(argv[1], "catalog") == 0) {
        status = dump_catalog(&arena);
    } else if (argc == 3 && strcmp(argv[1], "project") == 0) {
        status = read_json(&arena, argv[2], &input) ? dump_project(&arena, input) : 1;
    } else if (argc == 4 && strcmp(argv[1], "rules") == 0) {
        status = read_json(&arena, argv[3], &input) ? dump_rules(&arena, argv[2], input) : 1;
    } else if (argc == 3 && strcmp(argv[1], "check") == 0) {
        status = read_json(&arena, argv[2], &input) ? dump_check(&arena, input) : 1;
    } else if (argc == 3 && strcmp(argv[1], "program") == 0) {
        status = read_json(&arena, argv[2], &input) ? dump_program(&arena, input) : 1;
    } else if (argc == 3 && strcmp(argv[1], "prototypes") == 0) {
        status = read_json(&arena, argv[2], &input) ? dump_prototypes(&arena, input) : 1;
    } else if (argc == 4 && strcmp(argv[1], "report") == 0) {
        status = read_json(&arena, argv[3], &input) ? print_report(&arena, argv[2], input) : 1;
    } else {
        fprintf(stderr, "usage: analysis_tool catalog | project FILE | program FILE"
                        " | rules FAMILY FILE | prototypes FILE | report FORMAT FILE"
                        " | check FILE\n");
    }
    fflush(stdout);
    arena_free(&arena);
    return status;
}
