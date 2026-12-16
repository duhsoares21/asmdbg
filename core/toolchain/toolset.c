/*
 * toolchain/toolset.c — resolving the tools from the installed packages. See toolset.h.
 */
#include "toolchain/toolset.h"

#include <string.h>

#include "base/file.h"
#include "base/process.h"

static const char *const TOOL_NAMES[TOOL_COUNT] = { "gcc", "gdb", "cmake", "ninja", "nasm" };

const char *toolset_tool_name(ToolId tool) {
    return TOOL_NAMES[tool];
}

/* The package that brings `tool`, and the tool's path inside it. */
static const ToolchainPackage *package_of(ToolId tool, const char **path) {
    for (size_t i = 0; i < TOOLCHAIN_PACKAGE_COUNT; i++) {
        for (const ToolchainTool *own = TOOLCHAIN_PACKAGES[i].tools; own->tool != nullptr; own++) {
            if (strcmp(own->tool, TOOL_NAMES[tool]) == 0) {
                *path = own->path;
                return &TOOLCHAIN_PACKAGES[i];
            }
        }
    }
    return nullptr;
}

/* `relative` inside `folder`, slashes made backslashes; "." is the folder itself. */
static Str inside(Arena *arena, Str folder, const char *relative) {
    if (strcmp(relative, ".") == 0) {
        return folder;
    }
    char *copy = str_to_cstr(arena, str_from_cstr(relative));
    for (char *c = copy; *c != '\0'; c++) {
        *c = *c == '/' ? '\\' : *c;
    }
    return file_join(arena, folder, str_from_cstr(copy));
}

static void add_bin_dir(Arena *arena, Vec *bin_dirs, Str folder) {
    Str full = file_full_path(arena, folder);
    for (size_t i = 0; i < bin_dirs->count; i++) {
        if (file_same_path(file_full_path(arena, *(Str *)vec_at(bin_dirs, i)), full)) {
            return;
        }
    }
    *(Str *)vec_push(bin_dirs) = folder;
}

void toolset_resolve(Arena *arena, Toolset *toolset) {
    memset(toolset, 0, sizeof *toolset);
    toolset->root = toolchain_folder(arena);
    vec_init(&toolset->bin_dirs, arena, sizeof(Str));
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        const char *path = nullptr;
        const ToolchainPackage *package = package_of((ToolId)tool, &path);
        toolset->packages[tool] = package;
        if (package == nullptr
            || !toolchain_package_is_installed(arena, package, toolset->root)) {
            continue;
        }
        Str folder = toolchain_package_folder(arena, package, toolset->root);
        toolset->paths[tool] = inside(arena, folder, path);
        for (const char *const *bin = package->bin_dirs; *bin != nullptr; bin++) {
            add_bin_dir(arena, &toolset->bin_dirs, inside(arena, folder, *bin));
        }
    }
}

bool toolset_is_ready(const Toolset *toolset) {
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        if (toolset->paths[tool].length == 0) {
            return false;
        }
    }
    return true;
}

Str toolset_missing_text(Arena *arena, const Toolset *toolset) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        if (toolset->paths[tool].length == 0) {
            str_builder_append(&text, text.length > 0 ? STR_LIT(", ") : STR_LIT(""));
            str_builder_append(&text, str_from_cstr(TOOL_NAMES[tool]));
        }
    }
    return str_builder_result(&text);
}

Vec toolset_missing_packages(Arena *arena, const Toolset *toolset) {
    Vec keys;
    vec_init(&keys, arena, sizeof(Str));
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        if (toolset->paths[tool].length > 0 || toolset->packages[tool] == nullptr) {
            continue;
        }
        Str key = str_from_cstr(toolset->packages[tool]->key);
        bool is_listed = false;
        for (size_t i = 0; i < keys.count && !is_listed; i++) {
            is_listed = str_equal(*(Str *)vec_at(&keys, i), key);
        }
        if (!is_listed) {
            *(Str *)vec_push(&keys) = key;
        }
    }
    return keys;
}

static Value *string_array(Arena *arena, const Vec *strings) {
    Value *array = value_new_array(arena);
    for (size_t i = 0; i < strings->count; i++) {
        value_array_push(array, value_new_string(arena, *(Str *)vec_at(strings, i)));
    }
    return array;
}

static Value *tool_row(Arena *arena, const Toolset *toolset, int tool) {
    const ToolchainPackage *package = toolset->packages[tool];
    Value *row = value_new_object(arena);
    Str path = toolset->paths[tool];
    Str name = str_from_cstr(TOOL_NAMES[tool]);
    value_object_set(row, STR_LIT("tool"), value_new_string(arena, name));
    value_object_set(row, STR_LIT("path"),
                     path.length > 0 ? value_new_string(arena, path) : value_new_null(arena));
    value_object_set(row, STR_LIT("package"),
                     package != nullptr ? value_new_string(arena, str_from_cstr(package->key))
                                        : value_new_null(arena));
    value_object_set(row, STR_LIT("version"),
                     package != nullptr ? value_new_string(arena, str_from_cstr(package->version))
                                        : value_new_null(arena));
    value_object_set(row, STR_LIT("size"),
                     package != nullptr ? value_new_unsigned(arena, package->size)
                                        : value_new_null(arena));
    return row;
}

Value *toolset_status(Arena *arena, const Toolset *toolset) {
    Vec missing;
    vec_init(&missing, arena, sizeof(Str));
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        if (toolset->paths[tool].length == 0) {
            *(Str *)vec_push(&missing) = str_from_cstr(TOOL_NAMES[tool]);
        }
    }
    Vec packages = toolset_missing_packages(arena, toolset);
    uint64_t download_size = 0;
    for (size_t i = 0; i < packages.count; i++) {
        for (size_t k = 0; k < TOOLCHAIN_PACKAGE_COUNT; k++) {
            if (str_equal(str_from_cstr(TOOLCHAIN_PACKAGES[k].key), *(Str *)vec_at(&packages, i))) {
                download_size += TOOLCHAIN_PACKAGES[k].size;
            }
        }
    }
    Value *status = value_new_object(arena);
    value_object_set(status, STR_LIT("ready"), value_new_bool(arena, toolset_is_ready(toolset)));
    value_object_set(status, STR_LIT("missing"), string_array(arena, &missing));
    value_object_set(status, STR_LIT("missing_packages"), string_array(arena, &packages));
    value_object_set(status, STR_LIT("download_size"), value_new_unsigned(arena, download_size));
    value_object_set(status, STR_LIT("toolchain_dir"), value_new_string(arena, toolset->root));
    value_object_set(status, STR_LIT("bin_dirs"), string_array(arena, &toolset->bin_dirs));
    Value *tools = value_new_array(arena);
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        value_array_push(tools, tool_row(arena, toolset, tool));
    }
    value_object_set(status, STR_LIT("tools"), tools);
    return status;
}

void toolset_put_on_path(Arena *arena, const Toolset *toolset) {
    if (toolset->bin_dirs.count == 0) {
        return;
    }
    StrBuilder path;
    str_builder_init(&path, arena);
    for (size_t i = 0; i < toolset->bin_dirs.count; i++) {
        str_builder_append(&path, i > 0 ? STR_LIT(";") : STR_LIT(""));
        str_builder_append(&path, *(Str *)vec_at(&toolset->bin_dirs, i));
    }
    Str current = { 0 };
    (void)process_environment_variable(arena, STR_LIT("PATH"), &current);
    size_t start = 0;
    for (size_t i = 0; i <= current.length; i++) {
        if (i < current.length && current.data[i] != ';') {
            continue;
        }
        Str entry = str_slice(current, start, i);
        start = i + 1;
        bool is_toolchain = false;
        for (size_t d = 0; d < toolset->bin_dirs.count && !is_toolchain; d++) {
            is_toolchain = str_equal(*(Str *)vec_at(&toolset->bin_dirs, d), entry);
        }
        if (entry.length > 0 && !is_toolchain) {
            str_builder_append_char(&path, ';');
            str_builder_append(&path, entry);
        }
    }
    process_set_environment_variable(STR_LIT("PATH"), str_builder_result(&path));
}
