/*
 * nasm/unit.c — compilation units and their nasm flags. See unit.h.
 */
#include "nasm/unit.h"

void nasm_unit_init(NasmUnit *unit, Arena *arena) {
    *unit = (NasmUnit){ .format = STR_LIT("win64"), .nasm = STR_LIT("nasm") };
    vec_init(&unit->defines, arena, sizeof(Str));
    vec_init(&unit->include_dirs, arena, sizeof(Str));
    vec_init(&unit->build_flags, arena, sizeof(Str));
}

Vec nasm_unit_include_prefixes(Arena *arena, const NasmUnit *unit) {
    Vec prefixes;
    vec_init(&prefixes, arena, sizeof(Str));
    for (size_t i = 0; i < unit->include_dirs.count; i++) {
        Str folder = *(Str *)vec_at(&unit->include_dirs, i);
        bool has_slash = str_ends_with(folder, STR_LIT("/")) || str_ends_with(folder, STR_LIT("\\"));
        *(Str *)vec_push(&prefixes) = has_slash ? folder
                                                : str_format(arena, "%.*s/", STR_PRINT(folder));
    }
    return prefixes;
}

Vec nasm_unit_arguments(Arena *arena, const NasmUnit *unit) {
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    *(Str *)vec_push(&arguments) = STR_LIT("-f");
    *(Str *)vec_push(&arguments) = unit->format;
    for (size_t i = 0; i < unit->defines.count; i++) {
        Str define = *(Str *)vec_at(&unit->defines, i);
        *(Str *)vec_push(&arguments) = str_format(arena, "-D%.*s", STR_PRINT(define));
    }
    Vec prefixes = nasm_unit_include_prefixes(arena, unit);
    for (size_t i = 0; i < prefixes.count; i++) {
        Str prefix = *(Str *)vec_at(&prefixes, i);
        *(Str *)vec_push(&arguments) = str_format(arena, "-I%.*s", STR_PRINT(prefix));
    }
    return arguments;
}
