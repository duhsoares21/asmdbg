/*
 * tests/toolchain_tool.c — prints what the toolchain module does, for tests/test_core_toolchain.py
 * to compare with asmdbg/toolchain:
 *
 *     toolchain_tool packages                     the pinned packages, one field per line
 *     toolchain_tool human BYTES...               toolchain_human_size of each
 *     toolchain_tool install ROOT SPEC [KEYS...]  installs the packages described in SPEC (a
 *                                                 JSON list, the fields of Package) into ROOT
 *     toolchain_tool new-only-c DIR NAME cli|gui windows|linux|both sample|blank
 *                                                 creates a project without asm (phase C9 puts
 *                                                 it in the wizard) and prints its files
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/json.h"
#include "toolchain/new_project.h"
#include "toolchain/packages.h"

static const char *text_of(Arena *arena, const Value *object, const char *name) {
    const Value *value = value_object_get(object, str_from_cstr(name));
    return value != nullptr && value->kind == VALUE_STRING ? str_to_cstr(arena, value->string) : "";
}

/* A JSON list of strings as a nullptr-ended array. */
static const char *const *list_of(Arena *arena, const Value *object, const char *name) {
    const Value *list = value_object_get(object, str_from_cstr(name));
    size_t count = list != nullptr && list->kind == VALUE_ARRAY ? list->items.count : 0;
    const char **items = arena_alloc(arena, (count + 1) * sizeof *items);
    for (size_t i = 0; i < count; i++) {
        items[i] = str_to_cstr(arena, value_array_at(list, i)->string);
    }
    return items;
}

static ToolchainPackage package_of(Arena *arena, const Value *object) {
    const Value *tools = value_object_get(object, STR_LIT("tools"));
    ToolchainTool *own = arena_alloc(arena, (tools->members.count + 1) * sizeof *own);
    for (size_t i = 0; i < tools->members.count; i++) {
        const ValueMember *member = vec_at(&tools->members, i);
        own[i] = (ToolchainTool){ str_to_cstr(arena, member->key),
                                  str_to_cstr(arena, member->value->string) };
    }
    return (ToolchainPackage){
        .key = text_of(arena, object, "key"),
        .title = text_of(arena, object, "title"),
        .version = text_of(arena, object, "version"),
        .url = text_of(arena, object, "url"),
        .sha256 = text_of(arena, object, "sha256"),
        .size = (uint64_t)value_object_get(object, STR_LIT("size"))->integer,
        .strip = text_of(arena, object, "strip"),
        .tools = own,
        .bin_dirs = list_of(arena, object, "bin_dirs"),
        .license = text_of(arena, object, "license"),
        .license_url = text_of(arena, object, "license_url"),
        .source_url = text_of(arena, object, "source_url"),
        .components = list_of(arena, object, "components"),
        .exclude = list_of(arena, object, "exclude"),
        .license_files = list_of(arena, object, "license_files"),
    };
}

static void print_list(const char *key, const char *field, const char *const *items) {
    for (; *items != nullptr; items++) {
        printf("%s\t%s\t%s\n", key, field, *items);
    }
}

static int print_packages(void) {
    for (size_t i = 0; i < TOOLCHAIN_PACKAGE_COUNT; i++) {
        const ToolchainPackage *p = &TOOLCHAIN_PACKAGES[i];
        printf("%s\ttitle\t%s\n%s\tversion\t%s\n%s\turl\t%s\n%s\tsha256\t%s\n", p->key, p->title,
               p->key, p->version, p->key, p->url, p->key, p->sha256);
        printf("%s\tsize\t%llu\n%s\tstrip\t%s\n", p->key, (unsigned long long)p->size, p->key,
               p->strip);
        for (const ToolchainTool *tool = p->tools; tool->tool != nullptr; tool++) {
            printf("%s\ttool\t%s\t%s\n", p->key, tool->tool, tool->path);
        }
        print_list(p->key, "bin_dir", p->bin_dirs);
        printf("%s\tlicense\t%s\n%s\tlicense_url\t%s\n%s\tsource_url\t%s\n", p->key, p->license,
               p->key, p->license_url, p->key, p->source_url);
        print_list(p->key, "component", p->components);
        print_list(p->key, "exclude", p->exclude);
        print_list(p->key, "license_file", p->license_files);
    }
    return 0;
}

static const char *const PHASES[] = { "download", "extract", "done" };

static void print_progress([[maybe_unused]] void *context, const ToolchainPackage *package,
                           ToolchainPhase phase, uint64_t done, uint64_t total) {
    printf("progress: %s %s %llu %llu\n", package->key, PHASES[phase], (unsigned long long)done,
           (unsigned long long)total);
}

static int install(Arena *arena, int argc, char **argv) {
    Str text;
    Value *list;
    Error error;
    if (!file_read_all(arena, str_from_cstr(argv[3]), &text, &error)
        || !json_parse(arena, text, &list, &error)) {
        printf("error: %s\n", error.message);
        return 1;
    }
    ToolchainPackage *packages = arena_alloc(arena, list->items.count * sizeof *packages);
    for (size_t i = 0; i < list->items.count; i++) {
        packages[i] = package_of(arena, value_array_at(list, i));
    }
    ToolchainInstall install = {
        .packages = packages,
        .package_count = list->items.count,
        .root = str_from_cstr(argv[2]),
        .progress = print_progress,
    };
    Vec keys;
    vec_init(&keys, arena, sizeof(Str));
    for (int i = 4; i < argc; i++) {
        *(Str *)vec_push(&keys) = str_from_cstr(argv[i]);
    }
    Vec installed;
    if (!toolchain_install(arena, &install, &keys, &installed, &error)) {
        printf("error: %s\n", error.message);
        return 0;
    }
    printf("installed:");
    for (size_t i = 0; i < installed.count; i++) {
        printf(" %.*s", STR_PRINT(*(Str *)vec_at(&installed, i)));
    }
    printf("\n");
    return 0;
}

static int new_only_c(Arena *arena, char **argv) {
    NewProjectOptions options = new_project_defaults(str_from_cstr(argv[3]),
                                                     str_from_cstr(argv[2]));
    options.language = NEW_PROJECT_ONLY_C;
    options.kind = new_project_kind_from_text(str_from_cstr(argv[4]));
    options.has_windows = strcmp(argv[5], "linux") != 0;
    options.has_linux = strcmp(argv[5], "windows") != 0;
    options.has_sample = strcmp(argv[6], "sample") == 0;
    NewProjectResult result;
    Error error;
    if (!new_project_create(arena, &options, &result, &error)) {
        fprintf(stderr, "%s\n", error.message);
        return 1;
    }
    for (size_t i = 0; i < result.files.count; i++) {
        printf("%.*s\n", STR_PRINT(*(Str *)vec_at(&result.files, i)));
    }
    printf("main %.*s\n", STR_PRINT(result.main));
    return 0;
}

int main(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, 1 << 20);
    int status = 2;
    if (argc == 2 && strcmp(argv[1], "packages") == 0) {
        status = print_packages();
    } else if (argc >= 2 && strcmp(argv[1], "human") == 0) {
        for (int i = 2; i < argc; i++) {
            uint64_t bytes = strtoull(argv[i], nullptr, 10);
            printf("%.*s\n", STR_PRINT(toolchain_human_size(&arena, bytes)));
        }
        status = 0;
    } else if (argc >= 4 && strcmp(argv[1], "install") == 0) {
        status = install(&arena, argc, argv);
    } else if (argc == 7 && strcmp(argv[1], "new-only-c") == 0) {
        status = new_only_c(&arena, argv);
    } else {
        fprintf(stderr, "usage: toolchain_tool packages | human BYTES... | install ROOT SPEC"
                        " [KEYS...] | new-only-c DIR NAME KIND PLATFORMS SAMPLE\n");
    }
    arena_free(&arena);
    return status;
}
