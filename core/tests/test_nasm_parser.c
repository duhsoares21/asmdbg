/*
 * tests/test_nasm_parser.c — statements from preprocessed lines, and the symbol table built
 * from them (without running nasm). tests/test_core_nasm.py compares many more lines and whole
 * units with the Python front end.
 */
#include "nasm/parser.h"
#include "nasm/symbols.h"
#include "tests/check.h"

/* The statements of `text`, one line each, as if it came from nasm -E. */
static Vec parse(Arena *arena, const char *text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(NasmLine));
    Str all = str_from_cstr(text);
    size_t at = 0;
    int number = 0;
    while (at < all.length) {
        size_t end = at;
        while (end < all.length && all.data[end] != '\n') {
            end += 1;
        }
        number += 1;
        NasmPosition position = { STR_LIT("t.asm"), number };
        *(NasmLine *)vec_push(&lines) = (NasmLine){ str_slice(all, at, end), position, position,
                                                    false };
        at = end + 1;
    }
    return nasm_parse_lines(arena, &lines);
}

static const NasmStatement *statement(const Vec *statements, size_t index) {
    return vec_at(statements, index);
}

static void test_labels(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Vec s = parse(&arena, "main:\n.loop: dec rcx\nsize equ 4\n.end\n..@1.x: nop\n.after:");
    CHECK_STR(statement(&s, 1)->label->name, STR_LIT("main.loop"));
    CHECK(statement(&s, 1)->label->is_local);
    CHECK(statement(&s, 2)->op.kind == NASM_OP_EQU);
    CHECK_STR(statement(&s, 3)->label->name, STR_LIT("main.end"));      /* equ kept the parent */
    CHECK(!statement(&s, 3)->label->has_colon);
    CHECK(statement(&s, 4)->label->is_special);
    CHECK_STR(statement(&s, 5)->label->name, STR_LIT("main.after"));    /* ..@ kept it too */
    arena_free(&arena);
}

static void test_instructions(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Vec s = parse(&arena, "lock add dword [rbx + rcx*4 + 16], 1\n"
                          "default rel\n"
                          "mov rax, [msg]\n"
                          "mov ax, es:[bx]\n"
                          "jmp short .x\n"
                          "rep movsb\n"
                          "mov rax, [rax - rbx]\n"
                          "frobnicate eax");
    const NasmOperation *add = &statement(&s, 0)->op;
    CHECK(add->kind == NASM_OP_INSTRUCTION && add->prefix_count == 1);
    const NasmOperand *memory = &add->operands[0];
    CHECK(memory->kind == NASM_OPERAND_MEMORY && memory->size == 4);
    CHECK_STR(nasm_register_name(memory->memory.base), STR_LIT("rbx"));
    CHECK(memory->memory.scale == 4);
    CHECK_STR(memory->memory.displacement->text, STR_LIT("16"));
    CHECK(add->operands[1].kind == NASM_OPERAND_IMMEDIATE);
    CHECK(statement(&s, 2)->op.operands[1].memory.is_rip_relative);
    CHECK_STR(nasm_register_name(statement(&s, 3)->op.operands[1].memory.segment), STR_LIT("es"));
    CHECK(statement(&s, 4)->op.operands[0].jump == NASM_JUMP_SHORT);
    CHECK_STR(statement(&s, 5)->op.prefixes[0], STR_LIT("rep"));
    CHECK(statement(&s, 6)->op.kind == NASM_OP_UNKNOWN);
    CHECK_STR(statement(&s, 6)->op.reason, STR_LIT("registrador subtraido em operando de memoria"));
    CHECK_STR(statement(&s, 7)->op.reason, STR_LIT("instrucao desconhecida: 'frobnicate'"));
    arena_free(&arena);
}

static void test_data(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Vec s = parse(&arena, "msg db 'abc', 10, 0\ndw 'abc'\ntimes 4 dq 1.5\nbuf resw 8\n"
                          "global a, b:function\n");
    const NasmOperation *db = &statement(&s, 0)->op;
    CHECK(db->item_count == 3 && db->items[0].kind == NASM_ITEM_STRING);
    CHECK(nasm_data_size_once(db) == 5);
    CHECK(nasm_data_size_once(&statement(&s, 1)->op) == 4);         /* rounded to words */
    CHECK(statement(&s, 2)->op.times != nullptr);
    CHECK(statement(&s, 2)->op.items[0].kind == NASM_ITEM_FLOAT);
    CHECK(statement(&s, 3)->op.kind == NASM_OP_RESERVE && statement(&s, 3)->op.unit == 2);
    Vec names = nasm_directive_names(&arena, statement(&s, 4)->op.args);
    CHECK(names.count == 2);
    CHECK_STR(*(Str *)vec_at(&names, 1), STR_LIT("b"));
    arena_free(&arena);
}

static const NasmSymbol *symbol(const NasmSymbolTable *table, const char *name) {
    return map_get(&table->symbols, str_from_cstr(name));
}

static void test_symbols(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Vec s = parse(&arena, "section .data\n"
                          "msg: db 'hello', 0\n"
                          ".tail: db 1\n"
                          "msg_len equ $ - msg\n"
                          "table: times 3 dd 0\n"
                          "later equ after + 1\n"
                          "after equ 7\n"
                          "section .text\n"
                          "main: mov eax, 1\n"
                          "next: ret\n"
                          "struc point\n"
                          "absolute 0\n"
                          "point:\n"
                          ".x: resd 1\n"
                          ".y: resd 1\n"
                          "point_size equ 8\n");
    NasmSymbolTable table;
    nasm_build_symbols(&arena, nullptr, s, &table);
    CHECK(symbol(&table, "msg")->size == 7 && symbol(&table, "msg")->unit == 1);
    CHECK(symbol(&table, "msg.tail")->size == 1);
    int64_t value;
    CHECK(nasm_symbol_constant(&table, STR_LIT("msg_len"), &value) && value == 7);
    CHECK(symbol(&table, "table")->size == 12 && symbol(&table, "table")->unit == 4);
    CHECK(nasm_symbol_constant(&table, STR_LIT("later"), &value) && value == 8);
    CHECK(symbol(&table, "main")->has_value && !symbol(&table, "next")->has_value);
    const NasmSection *text = map_get(&table.sections, STR_LIT(".text"));
    CHECK(text->has_code && !text->has_size);
    const NasmStruc *point = map_get(&table.strucs, STR_LIT("point"));
    CHECK(point != nullptr && point->size == 8 && point->fields.count == 2);
    CHECK(((NasmField *)vec_at(&point->fields, 1))->offset == 4);
    CHECK(table.unresolved.count == 1);       /* "struc point": NASM's macro is not expanded */
    arena_free(&arena);
}

int main(void) {
    test_labels();
    test_instructions();
    test_data();
    test_symbols();
    return check_exit_code();
}
