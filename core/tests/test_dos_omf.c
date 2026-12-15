/*
 * tests/test_dos_omf.c — the OMF linker with objects written by hand, record by record.
 * tests/test_core_dos_omf.py compares it with the Python linker on objects made by NASM.
 */
#include <stdarg.h>
#include <string.h>

#include "dos/mz.h"
#include "dos/omf.h"
#include "tests/check.h"

/* An object being written: records of type, length (body + checksum), body, checksum. */
typedef struct {
    uint8_t bytes[512];
    size_t length;
} Object;

/* Appends a record: `count` body bytes follow as arguments. */
static void record(Object *object, uint8_t type, int count, ...) {
    uint8_t *at = object->bytes + object->length;
    at[0] = type;
    at[1] = (uint8_t)(count + 1);
    at[2] = 0;
    va_list bytes;
    va_start(bytes, count);
    for (int i = 0; i < count; i++) {
        at[3 + i] = (uint8_t)va_arg(bytes, int);
    }
    va_end(bytes);
    at[3 + count] = 0;                      /* checksum: the reader ignores it */
    object->length += (size_t)count + 4;
}

/* THEADR "t"; LNAMES CODE, STACK; SEGDEF CODE (public, byte-aligned, 4 bytes) and STACK
   (stack, 16 bytes). */
static void write_segments(Object *object) {
    record(object, 0x80, 2, 1, 't');
    record(object, 0x96, 11, 4, 'C', 'O', 'D', 'E', 5, 'S', 'T', 'A', 'C', 'K');
    record(object, 0x98, 6, 0x28, 4, 0, 1, 1, 1);
    record(object, 0x98, 6, 0x34, 16, 0, 2, 2, 1);
}

/* mov ax, seg STACK / ret, with the fixup, the public "go", and the start address. */
static void write_program(Object *object) {
    write_segments(object);
    record(object, 0x90, 8, 0, 1, 2, 'g', 'o', 0, 0, 0);
    record(object, 0xA0, 7, 1, 0, 0, 0xB8, 0x00, 0x00, 0xC3);
    record(object, 0x9C, 4, 0xC8, 0x01, 0x54, 0x02);     /* base of segment 2 at offset 1 */
    record(object, 0x8A, 5, 0xC0, 0x50, 0x01, 0x00, 0x00);
}

static bool read_object(Arena *arena, const Object *object, DosOmfModule *module, Error *error) {
    return dos_omf_read(arena, object->bytes, object->length, STR_LIT("dir\\t.obj"), module,
                        error);
}

static void test_reads_and_links_a_program(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Object object = { 0 };
    write_program(&object);
    DosOmfModule module;
    Error error;
    CHECK(read_object(&arena, &object, &module, &error));
    CHECK_STR(module.name, STR_LIT("t"));
    CHECK(module.segments.count == 3 && module.fixups.count == 1 && module.has_start);

    DosOmfLink link;
    CHECK(dos_omf_link(&arena, &module, 1, &link, &error));
    const DosOmfOutputSegment *code = vec_at(&link.segments, 0);
    const DosOmfOutputSegment *stack = vec_at(&link.segments, 1);
    CHECK(code->start == 0 && code->size == 4 && stack->start == 4 && stack->size == 16);
    CHECK(link.entry_cs == 0 && link.entry_ip == 0);
    CHECK(link.stack_ss == 0 && link.stack_sp == 20);
    CHECK(link.relocations.count == 1 && link.warnings.count == 0);
    CHECK(link.image_size == 5);                        /* the data, and the fixup's 4 bytes */
    const DosOmfSymbol *go = vec_at(&link.publics, 0);
    CHECK_STR(go->name, STR_LIT("go"));

    DosMzHeader header;
    CHECK(dos_mz_parse((const uint8_t *)link.exe.data, link.exe.length, &header, &error));
    CHECK(link.exe.length == 32 + 5 && header.relocation_count == 1);
    CHECK(header.min_alloc == 1 && header.sp == 20 && header.max_alloc == 0xFFFF);
    uint16_t segment;
    uint16_t offset;
    dos_mz_relocation((const uint8_t *)link.exe.data, &header, 0, &segment, &offset);
    CHECK(segment == 0 && offset == 1);

    Str map = dos_omf_map_text(&arena, &link);
    size_t found;
    CHECK(str_find(map, STR_LIT(" 00000H 00003H 00004H CODE               CODE\n"), &found));
    CHECK(str_find(map, STR_LIT("  0000:0000       go\n"), &found));
    CHECK(str_ends_with(map, STR_LIT("Program entry point at 0000:0000\nStack at 0000:0014\n")));
    Str summary = dos_omf_describe(&arena, &module);
    CHECK(str_starts_with(summary, STR_LIT("modulo: t\nsegmentos:\n  1. CODE ")));
    CHECK(str_ends_with(summary, STR_LIT("1 correcoes\nponto de entrada (..start): sim")));
    arena_free(&arena);
}

static void check_read_error(Object *object, const char *message) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    DosOmfModule module;
    Error error;
    CHECK(!read_object(&arena, object, &module, &error));
    CHECK_STR(str_from_cstr(error.message), str_from_cstr(message));
    arena_free(&arena);
}

static void check_link_error(Object *object, const char *message) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    DosOmfModule module;
    DosOmfLink link;
    Error error;
    CHECK(read_object(&arena, object, &module, &error));
    CHECK(!dos_omf_link(&arena, &module, 1, &link, &error));
    CHECK_STR(str_from_cstr(error.message), str_from_cstr(message));
    arena_free(&arena);
}

static void test_errors(void) {
    Object fixup_first = { 0 };
    write_segments(&fixup_first);
    record(&fixup_first, 0x9C, 4, 0xC8, 0x01, 0x54, 0x02);
    check_read_error(&fixup_first, "dir\\t.obj: FIXUPP sem registro de dados antes");

    Object bad_name = { 0 };
    record(&bad_name, 0x98, 6, 0x28, 4, 0, 9, 1, 1);
    check_read_error(&bad_name,
                     "t.obj: objeto OMF truncado ou invalido (registro 98h no byte 0)");

    Object absolute = { 0 };
    write_segments(&absolute);
    record(&absolute, 0x98, 9, 0x00, 0x00, 0xB8, 0, 2, 0, 1, 1, 1);
    check_read_error(&absolute, "t.obj: segmento absoluto CODE (absolute=) nao suportado pelo "
                                "linker do asmdbg; para acessar um endereco fixo, carregue o "
                                "segmento num registrador (mov ax, 0B800h / mov es, ax)");

    Object no_start = { 0 };
    write_segments(&no_start);
    check_link_error(&no_start,
                     "sem ponto de entrada: marque o inicio do programa com o label ..start");

    Object missing = { 0 };
    write_segments(&missing);
    record(&missing, 0x8C, 7, 2, 'z', 'z', 0, 1, 'a', 0);
    check_link_error(&missing, "simbolo externo sem definicao: a, zz");
}

int main(void) {
    test_reads_and_links_a_program();
    test_errors();
    return check_exit_code();
}
