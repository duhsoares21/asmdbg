/*
 * tests/test_docs_call_example.c — prototypes, type layouts and generated calls on small
 * cases. tests/test_core_docs.py compares every SDL function and the edge cases with the
 * Python version.
 */
#include "check.h"
#include "docs/c_prototype.h"
#include "docs/c_types.h"
#include "docs/call_example.h"

static void test_prototype(Arena *arena) {
    DocsPrototype prototype;
    CHECK(docs_prototype_parse(arena,
                               STR_LIT("extern SDL_DECLSPEC SDL_Window * SDLCALL SDL_CreateWindow("
                                       "const char *title, int w, int h, SDL_WindowFlags flags);"),
                               &prototype));
    CHECK_STR(prototype.name, STR_LIT("SDL_CreateWindow"));
    CHECK_STR(prototype.return_type, STR_LIT("SDL_Window *"));
    CHECK(prototype.parameters.count == 4);
    CHECK_STR(((DocsParameter *)vec_at(&prototype.parameters, 0))->type, STR_LIT("const char *"));
    CHECK_STR(((DocsParameter *)vec_at(&prototype.parameters, 3))->name, STR_LIT("flags"));
    CHECK(!prototype.is_variadic && !prototype.is_inline);
    CHECK(!docs_prototype_parse(arena, STR_LIT("#define SDL_INIT_VIDEO 0x20u"), &prototype));
}

static void test_layout(Arena *arena) {
    DocsTypes types;
    docs_types_init(&types, arena, nullptr, 0);
    docs_types_add_code(&types, STR_LIT("typedef struct SDL_FRect { float x; float y; float w; "
                                        "float h; } SDL_FRect;\n"
                                        "typedef struct { char tag; double value; } Tagged;"));
    const DocsType *rect = docs_types_resolve(&types, STR_LIT("SDL_FRect"));
    CHECK(rect->kind == DOCS_TYPE_STRUCT && rect->size == 16 && rect->alignment == 4);
    const DocsType *tagged = docs_types_resolve(&types, STR_LIT("Tagged"));
    CHECK(tagged->size == 16 && tagged->fields.count == 2);
    CHECK(((DocsField *)vec_at(&tagged->fields, 1))->offset == 8);
    CHECK(docs_types_resolve(&types, STR_LIT("const SDL_FRect *"))->kind == DOCS_TYPE_POINTER);
    CHECK(docs_types_resolve(&types, STR_LIT("unsigned short int"))->size == 2);
    CHECK(docs_types_resolve(&types, STR_LIT("SDL_Window"))->kind == DOCS_TYPE_UNKNOWN);
}

static void test_calls(Arena *arena) {
    DocsTypes types;
    docs_types_init(&types, arena, nullptr, 0);
    DocsPrototype prototype;
    CHECK(docs_prototype_parse(arena, STR_LIT("bool SDL_SetHint(const char *name, int value);"),
                               &prototype));
    Str text;
    Str reason;
    CHECK(docs_call_example_sysv(arena, &prototype, &types, &text, &reason));
    CHECK_STR(text, STR_LIT("default rel\nextern SDL_SetHint\n\nsection .bss\nname:   resq 1\n"
                            "value:  resd 1\nresult: resb 1\n\nsection .text\n"
                            "    mov rdi, [name]\n    mov esi, [value]\n"
                            "    call SDL_SetHint wrt ..plt\n    mov [result], al"));
    CHECK(docs_call_example_win64(arena, &prototype, &types, &text, &reason));
    CHECK_STR(text, STR_LIT("default rel\nextern __imp_SDL_SetHint\n\nsection .bss\n"
                            "name:   resq 1\nvalue:  resd 1\nresult: resb 1\n\n"
                            "section .text\n    sub rsp, 32\n"
                            "    mov rcx, [name]\n    mov edx, [value]\n"
                            "    call [rel __imp_SDL_SetHint]\n    add rsp, 32\n"
                            "    mov [result], al"));
    CHECK_STR(docs_call_example_c(arena, &prototype),
              STR_LIT("bool result = SDL_SetHint(name, value);"));

    /* A pointer to an undeclared type is fine; the undeclared type itself is not. */
    CHECK(docs_prototype_parse(arena, STR_LIT("void f(SDL_Window *window, Opaque thing);"),
                               &prototype));
    CHECK(!docs_call_example_sysv(arena, &prototype, &types, &text, &reason));
    CHECK_STR(reason, STR_LIT("f: tipo desconhecido 'Opaque' no parametro thing"));
}

int main(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    test_prototype(&arena);
    test_layout(&arena);
    test_calls(&arena);
    arena_free(&arena);
    return check_exit_code();
}
