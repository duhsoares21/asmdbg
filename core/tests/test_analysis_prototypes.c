/*
 * tests/test_analysis_prototypes.c — C types and declarations read by analysis/prototypes.
 */
#include "analysis/prototypes.h"
#include "tests/check.h"

static void test_types(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Prototypes linux_types;
    Prototypes windows_types;
    prototypes_init(&linux_types, &arena, false);
    prototypes_init(&windows_types, &arena, true);

    CHECK(prototypes_type(&linux_types, STR_LIT("unsigned long")).bits == 64);
    CHECK(prototypes_type(&windows_types, STR_LIT("unsigned long")).bits == 32);
    CHECK(prototypes_type(&windows_types, STR_LIT("long long int")).bits == 64);
    CHECK(prototypes_type(&linux_types, STR_LIT("Uint8")).bits == 8);
    CHECK(prototypes_type(&linux_types, STR_LIT("_Bool")).kind == CTYPE_BOOL);
    CHECK(prototypes_type(&linux_types, STR_LIT("long double")).bits == 64);
    CHECK(prototypes_type(&linux_types, STR_LIT("Mystery")).kind == CTYPE_UNKNOWN);

    CType text = prototypes_type(&linux_types, STR_LIT("const char **"));
    CHECK(text.kind == CTYPE_POINTER && text.level == 2);
    CHECK_STR(ctype_text(&arena, text), STR_LIT("char**"));
    CHECK_STR(ctype_text(&arena, ctype_target(text)), STR_LIT("char*"));
    CHECK(ctype_target(ctype_target(text)).kind == CTYPE_UNKNOWN);
    CHECK_STR(ctype_text(&arena, ctype_address(text)), STR_LIT("char***"));
    arena_free(&arena);
}

static void test_declarations(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Prototypes prototypes;
    prototypes_init(&prototypes, &arena, true);
    prototypes_read(&prototypes,
                    STR_LIT("typedef unsigned int Flags;\n"
                            "typedef struct Window Window;\n"
                            "/* int hidden(void); */\n"
                            "Window *open_window(const char *title, Flags flags, ...);\n"
                            "int area(int w, int h) { return w * h; }\n"),
                    STR_LIT("w.c"));

    const CFunction *open = prototypes_function(&prototypes, STR_LIT("open_window"));
    CHECK(open != nullptr && open->is_variadic && !open->is_defined && open->line == 4);
    CHECK_STR(ctype_text(&arena, open->result), STR_LIT("Window*"));
    CHECK(open->parameters.count == 2);
    const CParameter *flags = vec_at(&open->parameters, 1);
    CHECK_STR(flags->name, STR_LIT("flags"));
    CHECK(flags->type.kind == CTYPE_INT && flags->type.bits == 32);

    const CFunction *area = prototypes_function(&prototypes, STR_LIT("area"));
    CHECK(area != nullptr && area->is_defined && area->line == 5);
    CHECK(prototypes_function(&prototypes, STR_LIT("hidden")) == nullptr);
    arena_free(&arena);
}

int main(void) {
    test_types();
    test_declarations();
    return check_exit_code();
}
