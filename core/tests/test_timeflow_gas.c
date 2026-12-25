/*
 * tests/test_timeflow_gas.c — the TimeFlow instrumentation of gcc's assembly
 * (timeflow/gas_text.h, timeflow/gas_instrument.h): the rewriting of gcc's instructions in
 * NASM syntax, which instructions get a write, fill or block record, the source lines the
 * map gives them (from .loc), inline assembly left alone, and the text written for the
 * static analysis. The end-to-end behaviour (building a C project, recording, comparing) is
 * in tests/test_core_timeflow_c.py.
 */
#include <string.h>

#include "tests/check.h"
#include "timeflow/gas_instrument.h"
#include "timeflow/gas_text.h"
#include "timeflow/x64_layout.h"

static const char SOURCE[] = "C:/p/main.c";

static bool has(Str text, const char *piece) {
    size_t at;
    return str_find(text, str_from_cstr(piece), &at);
}

static size_t count_of(Str text, const char *piece) {
    size_t count = 0;
    Str needle = str_from_cstr(piece);
    size_t at;
    while (str_find(text, needle, &at)) {
        count++;
        text = str_slice(text, at + needle.length, text.length);
    }
    return count;
}

static void check_translation(const char *gas, const char *nasm) {
    Arena arena;
    arena_init(&arena, 16 * 1024);
    CHECK_STR(gas_translate(&arena, str_from_cstr(gas), false).nasm, str_from_cstr(nasm));
    arena_free(&arena);
}

static void test_translate(void) {
    check_translation("\tmov\teax, DWORD PTR \"ball_counter\"[rip]",
                      "mov eax, dword [rel ball_counter]");
    check_translation("\tlea\trax, \"balls\"[rip+8]", "lea rax, [rel balls+8]");
    check_translation("\tmov\tDWORD PTR -4[rbp], 0", "mov dword [rbp-4], 0");
    check_translation("\tmov\tQWORD PTR 16[rbp], rcx", "mov qword [rbp+16], rcx");
    check_translation("\tlea\trdx, 0[0+rax*4]", "lea rdx, [0+rax*4]");
    check_translation("\tmovss\tDWORD PTR [rdx+rax], xmm0", "movss dword [rdx+rax], xmm0");
    check_translation("\tmovss\txmm0, DWORD PTR .LC0[rip]", "movss xmm0, dword [rel ..@LC0]");
    check_translation("\tjl\t.L3", "jl ..@L3");
    check_translation("\tcall\t\"printf\"", "call printf");
    check_translation("\tcall\t[QWORD PTR __imp_puts[rip]]", "call qword [rel __imp_puts]");
    check_translation("\trep stosq QWORD PTR es:[rdi], rax", "rep stosq");
    check_translation("\tmovsd\tQWORD PTR [rax], xmm1", "movsd qword [rax], xmm1");
    check_translation("\tmovabs\trax, 81985529216486895", "mov rax, 81985529216486895");
    check_translation("\tfstp\tTBYTE PTR [rax]", "fstp tword [rax]");
    check_translation("\tfxch\tst(1)", "fxch st1");
    check_translation("\tmovaps\tXMMWORD PTR \"v\"[rip+16], xmm0", "movaps oword [rel v+16], xmm0");
    check_translation("\tmov\trax, QWORD PTR gs:48", "mov rax, qword [gs:48]");
    check_translation("\tlock add\tDWORD PTR \"n\"[rip], 1", "lock add dword [rel n], 1");
    check_translation("\tmov\tDWORD PTR \"byte\"[rip], 1", "mov dword [rel $byte], 1");
    Arena arena;
    arena_init(&arena, 16 * 1024);
    /* For the analysis, the address of an external variable (through gcc's .refptr) is the
       variable's own address. */
    Str load = STR_LIT("\tmov\trax, QWORD PTR .refptr.other_counter[rip]");
    CHECK_STR(gas_translate(&arena, load, true).nasm, STR_LIT("lea rax, [rel other_counter]"));
    CHECK_STR(gas_translate(&arena, load, false).nasm,
              STR_LIT("mov rax, qword [rel ..@refptr.other_counter]"));
    CHECK_STR(gas_address(STR_LIT("DWORD PTR \"balls\"[rip+8]")), STR_LIT("\"balls\"[rip+8]"));
    CHECK(gas_string_bytes(STR_LIT("\"ab\\12\\0\"")) == 4);
    GasLine label = gas_read_line(STR_LIT("\"setup_balls\":\r"));
    CHECK(label.kind == GAS_LINE_LABEL);
    CHECK_STR(label.name, STR_LIT("setup_balls"));
    arena_free(&arena);
}

static const char PROGRAM[] =
    "\t.file\t\"main.c\"\n"
    "\t.intel_syntax noprefix\n"
    "\t.text\n"
    "\t.file 0 \"C:/p\" \"C:/p/main.c\"\n"
    ".lcomm \"ball_counter\",4,4\n"
    "\t.globl\t\"balls\"\n"
    "\t.bss\n"
    "\t.align 32\n"
    "\"balls\":\n"
    "\t.space 64\n"
    "\t.text\n"
    "\t.def\t\"f\";\t.scl\t3;\t.type\t32;\t.endef\n"
    "\t.seh_proc\t\"f\"\n"
    "\"f\":\n"
    ".LFB1:\n"
    "\t.file 1 \"C:/p/main.c\"\n"
    "\t.loc 1 10 1\n"
    "\tpush\trbp\n"
    "\t.seh_pushreg\trbp\n"
    "\tmov\trbp, rsp\n"
    "\t.seh_endprologue\n"
    "\t.loc 1 11 5\n"
    "\tmov\tDWORD PTR -4[rbp], 0\n"
    "\tjmp\t.L2\n"
    ".L3:\n"
    "\t.loc 1 12 9\n"
    "\tmov\teax, DWORD PTR \"ball_counter\"[rip]\n"
    "\tcdqe\n"
    "\tlea\trdx, 0[0+rax*4]\n"
    "\tlea\trax, \"balls\"[rip+8]\n"
    "\tmov\tDWORD PTR [rdx+rax], 3\n"
    ".LBB2:\n"
    "\t.loc 1 13 9\n"
    "\tadd\tDWORD PTR \"ball_counter\"[rip], 1\n"
    "\trep stosq QWORD PTR es:[rdi], rax\n"
    ".L2:\n"
    "\t.loc 1 14 5\n"
    "\tcmp\tDWORD PTR \"ball_counter\"[rip], 2\n"
    "\tjle\t.L3\n"
    "/APP\n"
    " # 40 \"C:/p/main.c\" 1\n"
    "\tmov DWORD PTR [rax], 1\n"
    " # 0 \"\" 2\n"
    "/NO_APP\n"
    "\t.loc 1 15 1\n"
    "\tpop\trbp\n"
    "\tret\n"
    "\t.seh_endproc\n"
    "\t.section .rdata,\"dr\"\n"
    ".LC0:\n"
    "\t.ascii \"hi\\12\\0\"\n"
    "\t.section\t.debug_info,\"dr\"\n"
    ".Ldebug_info0:\n"
    "\t.long\t0x2d0\n";

/* The flags the map gives the n-th instruction of line `line` (-1: none listed). */
static int flags_of(Arena *arena, Str text, int line, int nth) {
    Str key = str_format(arena, "\t.long 0, %d, ", line);
    size_t at;
    for (int i = 0; i <= nth; i++) {
        if (!str_find(text, key, &at)) {
            return -1;
        }
        if (i < nth) {
            text = str_slice(text, at + key.length, text.length);
        }
    }
    int value = 0;
    for (size_t i = at + key.length; i < text.length && text.data[i] >= '0'
                                     && text.data[i] <= '9'; i++) {
        value = value * 10 + (text.data[i] - '0');
    }
    return value;
}

static TfxGasOutput instrument(Arena *arena, int frame_line, TfxStats *stats) {
    TfxOptions options = { 0 };
    if (frame_line > 0) {
        options.frame_file = STR_LIT(SOURCE);
        options.frame_line = frame_line;
    }
    return tfx_instrument_gas(arena, str_from_cstr(PROGRAM), STR_LIT(SOURCE), &options, stats);
}

static void test_records(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    Str out = instrument(&arena, 0, &stats).assembly;
    /* function entry: a block record (the RVA goes through .rva: GNU as has no image-relative
       immediate) before push rbp */
    CHECK(has(out, "\t.byte 0xC7, 0x00\n\t.rva .Ltfi0\n"));
    CHECK(has(out, ".Ltfi0:\n\tpush\trbp\n"));
    CHECK(flags_of(&arena, out, 10, 0) == TFX_INSTRUCTION_BLOCK);
    CHECK(flags_of(&arena, out, 10, 1) == 0);                   /* mov rbp, rsp */
    CHECK(flags_of(&arena, out, 11, 0) == TFX_INSTRUCTION_STACK);
    CHECK(flags_of(&arena, out, 11, 1) == TFX_INSTRUCTION_JUMP);
    /* .L3 starts a block; .LBB2 (debug information only) does not */
    CHECK(flags_of(&arena, out, 12, 0) == TFX_INSTRUCTION_BLOCK);
    CHECK(flags_of(&arena, out, 13, 0) == TFX_INSTRUCTION_WRITE);
    /* the indexed store: the write record keeps off rdx and rax and reads the GAS address */
    CHECK(flags_of(&arena, out, 12, 4) == TFX_INSTRUCTION_WRITE);
    CHECK(has(out, "\tmov QWORD PTR gs:[0x1668], rcx\n\tmov QWORD PTR gs:[0x1670], rbx\n"));
    CHECK(has(out, "\tlea rbx, [rdx+rax]\n"));
    CHECK(has(out, "\tmov DWORD PTR [rcx], 0x80000004\n"));
    CHECK(has(out, "\tlea rcx, \"ball_counter\"[rip]\n"));
    /* rep stos: a fill record */
    CHECK(flags_of(&arena, out, 13, 1) == TFX_INSTRUCTION_FILL);
    CHECK(has(out, "\tmov DWORD PTR [rdx], 0x90000008\n\tmov [rdx + 4], rdi\n"));
    CHECK(flags_of(&arena, out, 14, 0) == TFX_INSTRUCTION_BLOCK);
    CHECK(flags_of(&arena, out, 14, 1) == TFX_INSTRUCTION_JUMP);
    /* after the conditional jump and the inline asm, a new block */
    CHECK(flags_of(&arena, out, 15, 0) == TFX_INSTRUCTION_BLOCK);
    /* the inline asm is kept as it is, without records */
    CHECK(has(out, "/APP\n # 40 \"C:/p/main.c\" 1\n\tmov DWORD PTR [rax], 1\n"));
    CHECK(stats.instructions == 15 && stats.writes == 2 && stats.fills == 1);
    CHECK(stats.unseen == 1 && stats.stack == 1);
    /* directives stay; the map comes last */
    CHECK(has(out, "\t.seh_pushreg\trbp\n") && has(out, "\t.long\t0x2d0\n"));
    CHECK(has(out, "\t.section .tfmap,\"dr\"\n\t.p2align 2\n.Ltfmap_start:\n"));
    CHECK(has(out, "\t.long 0x314D4654, .Ltfmap_end - .Ltfmap_start, 1, 15\n"));
    CHECK(has(out, "\t.long 11\n\t.byte 67,58,47,112,47,109,97,105,110,46,99\n"));
    CHECK(count_of(out, "\t.rva .Ltfi") == stats.blocks + 15);
    CHECK(stats.frames == 0 && !has(out, "call __tf_frame"));
    arena_free(&arena);
}

static void test_frame_marker(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    Str out = instrument(&arena, 13, &stats).assembly;
    CHECK(stats.frames == 1);
    CHECK(flags_of(&arena, out, 13, 0)
          == (TFX_INSTRUCTION_BLOCK | TFX_INSTRUCTION_WRITE | TFX_INSTRUCTION_FRAME));
    CHECK(has(out, "\tcall __tf_frame\n\tmov QWORD PTR gs:[0x1668], rax\n"));
    arena_free(&arena);
}

/* gcc loads a DLL's function into a register and calls it. */
static void test_painting_call(void) {
    static const char CALL[] =
        "\t.text\n\"f\":\n"
        "\tmov\trax, QWORD PTR __imp_ReleaseDC[rip]\n"
        "\tcall\trax\n"
        "\tcall\t\"SDL_RenderPresent\"\n"
        "\tmov\trax, QWORD PTR __imp_GetDC[rip]\n"
        "\tcall\trax\n";
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    TfxOptions options = { 0 };
    Str out = tfx_instrument_gas(&arena, str_from_cstr(CALL), STR_LIT(SOURCE), &options, &stats)
                  .assembly;
    CHECK(stats.paints == 2 && count_of(out, "\tcall __tf_painted\n") == 2);
    CHECK(has(out, "\tcall\trax\n\tcall __tf_painted\n"));
    CHECK(has(out, "\tcall\t\"SDL_RenderPresent\"\n\tcall __tf_painted\n"));
    arena_free(&arena);
}

static void test_analysis_text(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    Str text = instrument(&arena, 0, &stats).analysis;
    /* data with their sizes; .lcomm in .bss */
    CHECK(has(text, "[section .bss]\nball_counter: resb 4\n"));
    CHECK(has(text, "global balls\nsection .bss\nballs:\ntimes 64 db 0\n"));
    CHECK(has(text, "section .rdata\n..@LC0:\ntimes 4 db 0\n"));
    /* every instruction once, under its C line; nothing from the debug sections */
    CHECK(has(text, "f:\n..@LFB1:\n%line 10+0 C:/p/main.c\n    push rbp\n    mov rbp, rsp\n"));
    CHECK(has(text, "..@L3:\n%line 12+0 C:/p/main.c\n    mov eax, dword [rel ball_counter]\n"));
    CHECK(has(text, "    mov dword [rdx+rax], 3\n"));
    CHECK(count_of(text, "\n    ") == 15);
    CHECK(!has(text, "debug_info") && !has(text, "0x2d0"));
    arena_free(&arena);
}

int main(void) {
    test_translate();
    test_records();
    test_frame_marker();
    test_painting_call();
    test_analysis_text();
    return check_exit_code();
}
