/*
 * tests/test_timeflow_x64.c — the x86-64 instrumentation of TimeFlow
 * (timeflow/x64_instrument.h): which instructions get a write, fill or block record, which
 * are left out (stack) or marked unseen (atomics, string copies), the registers the added
 * code picks and where the frame marker's call goes.
 *
 * The lines are given as `nasm -E` would give them (one NasmLine per line, all from one
 * file), and the checks read the added code and the .tfmap entries in the output text. The
 * end-to-end behaviour (assembling, running, rebuilding memory) is in
 * tests/test_core_timeflow_x64.py.
 */
#include <string.h>

#include "nasm/preprocess.h"
#include "tests/check.h"
#include "timeflow/x64_instrument.h"
#include "timeflow/x64_layout.h"
#include "timeflow/x64_ring.h"

static const char FILE_NAME[] = "C:/p/main.asm";

static Vec lines_of(Arena *arena, const char *text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(NasmLine));
    Str rest = str_from_cstr(text);
    int number = 1;
    while (rest.length > 0) {
        size_t end = 0;
        while (end < rest.length && rest.data[end] != '\n') {
            end++;
        }
        NasmPosition position = { STR_LIT(FILE_NAME), number++ };
        *(NasmLine *)vec_push(&lines) = (NasmLine){ .text = str_slice(rest, 0, end),
                                                    .position = position, .site = position };
        rest = str_slice(rest, end < rest.length ? end + 1 : end, rest.length);
    }
    return lines;
}

static Str instrument(Arena *arena, const char *text, int frame_line, TfxStats *stats) {
    Vec lines = lines_of(arena, text);
    TfxOptions options = { 0 };
    if (frame_line > 0) {
        options.frame_file = STR_LIT(FILE_NAME);
        options.frame_line = frame_line;
    }
    return tfx_instrument(arena, &lines, &options, stats);
}

static bool has(Str text, const char *piece) {
    size_t at;
    return str_find(text, str_from_cstr(piece), &at);
}

/* The flags the .tfmap gives the instruction of `line` (-1: none listed). */
static int flags_of(Arena *arena, Str text, int line) {
    Str key = str_format(arena, "wrt ..imagebase, 0, %d, ", line);
    size_t at;
    if (!str_find(text, key, &at)) {
        return -1;
    }
    int value = 0;
    for (size_t i = at + key.length; i < text.length && text.data[i] >= '0'
                                     && text.data[i] <= '9'; i++) {
        value = value * 10 + (text.data[i] - '0');
    }
    return value;
}

static const char PROGRAM[] =
    "[section .data]\n"                             /* 1 */
    "counter dd 0\n"                                /* 2 */
    "[section .text]\n"                             /* 3 */
    "f:\n"                                          /* 4 */
    "    mov [rbx + rcx*4], eax\n"                  /* 5 */
    "    mov [rsp + 8], eax\n"                      /* 6 */
    "    mov qword [rbp - 8], 1\n"                  /* 7 */
    "    lock inc dword [counter]\n"                /* 8 */
    "    xchg [counter], eax\n"                     /* 9 */
    "    rep movsb\n"                               /* 10 */
    "    rep stosd\n"                               /* 11 */
    "    stosb\n"                                   /* 12 */
    "    movups [counter], xmm1\n"                  /* 13 */
    "    fstp tword [counter]\n"                    /* 14 */
    "    cmp [counter], eax\n"                      /* 15 */
    "    jz .done\n"                                /* 16 */
    "    inc dword [counter]\n"                     /* 17 */
    "    call f\n"                                  /* 18 */
    "    mov [counter], al\n"                       /* 19 */
    ".done:\n"                                      /* 20 */
    "    ret\n"                                     /* 21 */
    "table: dq f, f\n"                              /* 22 */
    "    mov [fs:0x30], rax\n";                     /* 23 */

static void test_stores(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    Str out = instrument(&arena, PROGRAM, 0, &stats);

    /* An indirect store: the added code keeps off rbx and rcx. */
    CHECK(flags_of(&arena, out, 5) == (TFX_INSTRUCTION_BLOCK | TFX_INSTRUCTION_WRITE));
    CHECK(has(out, " lea rdx, [rbx + rcx*4]\n"));
    CHECK(has(out, " mov dword [rax], 0x80000004\n"));
    CHECK(has(out, " mov [gs:0x1668], rax\n mov [gs:0x1670], rdx\n"));
    /* The stack is left out. */
    CHECK(flags_of(&arena, out, 6) == TFX_INSTRUCTION_STACK);
    CHECK(flags_of(&arena, out, 7) == TFX_INSTRUCTION_STACK);
    /* Atomics and string copies are unseen; fs:/gs: addresses too. */
    CHECK(flags_of(&arena, out, 8) == TFX_INSTRUCTION_UNSEEN);
    CHECK(flags_of(&arena, out, 9) == TFX_INSTRUCTION_UNSEEN);
    CHECK(flags_of(&arena, out, 10) == TFX_INSTRUCTION_UNSEEN);
    CHECK(flags_of(&arena, out, 23) == TFX_INSTRUCTION_UNSEEN);
    /* stos: a fill record with the count from rcx, or 1. */
    CHECK(flags_of(&arena, out, 11) == TFX_INSTRUCTION_FILL);
    CHECK(has(out, " mov dword [rdx], 0x90000004\n"));
    CHECK(has(out, " mov [rdx + 12], rcx\n"));
    CHECK(flags_of(&arena, out, 12) == TFX_INSTRUCTION_FILL);
    CHECK(has(out, " mov dword [rdx], 0x90000001\n"));
    CHECK(has(out, " mov qword [rdx + 12], 1\n"));
    /* 16 bytes from the register's width, 10 from tword. */
    CHECK(has(out, " mov dword [rax], 0x80000010\n"));
    CHECK(has(out, " mov dword [rax], 0x8000000A\n"));
    CHECK(has(out, " mov [rax + 20], rcx\n"));          /* the second 8 bytes of movups */
    /* A compare writes nothing. */
    CHECK(flags_of(&arena, out, 15) == 0);
    CHECK(flags_of(&arena, out, 19) == (TFX_INSTRUCTION_BLOCK | TFX_INSTRUCTION_WRITE));
    CHECK(stats.writes == 5 && stats.fills == 2 && stats.stack == 2 && stats.unseen == 4);
    arena_free(&arena);
}

static void test_blocks(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    Str out = instrument(&arena, PROGRAM, 0, &stats);
    /* After a label, a conditional jump and a call; not inside straight code. */
    CHECK((flags_of(&arena, out, 5) & TFX_INSTRUCTION_BLOCK) != 0);
    CHECK((flags_of(&arena, out, 6) & TFX_INSTRUCTION_BLOCK) == 0);
    CHECK((flags_of(&arena, out, 17) & TFX_INSTRUCTION_BLOCK) != 0);
    CHECK((flags_of(&arena, out, 19) & TFX_INSTRUCTION_BLOCK) != 0);
    CHECK((flags_of(&arena, out, 21) & TFX_INSTRUCTION_BLOCK) != 0);
    CHECK(stats.blocks == 4);
    /* No added code between the table's label and its data. */
    CHECK(has(out, "table: dq f, f\n"));
    CHECK(stats.frames == 0 && !has(out, "call __tf_frame"));
    /* The original lines keep their place; added code is attributed to its instruction. */
    CHECK(has(out, "%line 5+0 C:/p/main.asm\n"));
    CHECK(has(out, "%line 6+1 C:/p/main.asm\n"));
    CHECK(has(out, "..@tfi0:     mov [rbx + rcx*4], eax\n"));
    arena_free(&arena);
}

static void test_frame_marker(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    /* The marker named on the label: the call goes before the next instruction. */
    Str out = instrument(&arena, PROGRAM, 20, &stats);
    CHECK(stats.frames == 1);
    CHECK(flags_of(&arena, out, 21) == (TFX_INSTRUCTION_BLOCK | TFX_INSTRUCTION_FRAME));
    size_t call;
    size_t record;
    CHECK(str_find(out, STR_LIT(" call __tf_frame\n"), &call));
    CHECK(str_find(str_slice(out, call, out.length), STR_LIT("..@tfi"), &record));
    CHECK(has(out, ".done:\n"));
    /* Named on an instruction line it is that instruction. */
    out = instrument(&arena, PROGRAM, 17, &stats);
    CHECK(stats.frames == 1);
    CHECK(flags_of(&arena, out, 17)
          == (TFX_INSTRUCTION_BLOCK | TFX_INSTRUCTION_WRITE | TFX_INSTRUCTION_FRAME));
    arena_free(&arena);
}

/* The return of a call that shows or paints is noted, however the call is written. */
static void test_painting_calls(void) {
    static const char CALLS[] =
        "f:\n"
        "    call SDL_RenderPresent_sysv\n"         /* 2: a wrapper's name */
        "    test eax, eax\n"
        "    call [rel __imp_SwapBuffers]\n"        /* 4: the import itself */
        "    mov rax, [rel __imp_EndPaint]\n"
        "    mov edx, 1\n"
        "    call rax\n"                            /* 7: a register loaded from it */
        "    call rax\n"                            /* 8: a call loses rax */
        "    mov rbx, [rel __imp_GdiFlush]\n"
        "    call Update\n"                         /* 10: another function */
        "    call rbx\n"                            /* 11: kept over the call */
        "    mov rbx, [rel __imp_Sleep]\n"
        "    call rbx\n"                            /* 13 */
        "    call SDL_RenderPresentation\n"         /* 14 */
        "    mov rsi, [rel __imp_GdiFlush]\n"
        "g:\n"
        "    call rsi\n";                           /* 17: another function's register */
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfxStats stats;
    Str out = instrument(&arena, CALLS, 0, &stats);
    CHECK(stats.paints == 4);
    static const int LINES[] = { 2, 4, 7, 11 };
    for (size_t i = 0; i < sizeof LINES / sizeof LINES[0]; i++) {
        Str added = str_format(&arena, "%%line %d+0 %s\n call __tf_painted\n", LINES[i],
                               FILE_NAME);
        CHECK(has(out, added.data));
    }
    CHECK(has(out, " call SDL_RenderPresent_sysv\n%line 2+0 C:/p/main.asm\n call __tf_painted\n"));
    arena_free(&arena);
}

static void note(TfxMoments *moments, uint64_t frame, uint64_t time) {
    moments->frame[moments->count % TFX_MOMENTS] = frame;
    moments->time[moments->count % TFX_MOMENTS] = time;
    moments->count += 1;
}

/* The frame an image that arrived at a moment is tagged with. */
static void test_frame_painted_by(void) {
    static TfxHeader header;
    CHECK(tfx_frame_painted_by(&header, 5000) == 0);
    for (uint64_t frame = 1; frame <= 3; frame++) {
        note(&header.began, frame, frame * 1000);
    }
    /* no painting call known: the frame that had begun */
    CHECK(tfx_frame_painted_by(&header, 500) == 0);
    CHECK(tfx_frame_painted_by(&header, 2999) == 2);
    CHECK(tfx_frame_painted_by(&header, 9000) == 3);
    /* frame 2 painted nothing */
    note(&header.painted, 1, 1500);
    note(&header.painted, 3, 3500);
    CHECK(tfx_frame_painted_by(&header, 1400) == 0);
    CHECK(tfx_frame_painted_by(&header, 3400) == 1);
    CHECK(tfx_frame_painted_by(&header, 3500) == 3);
    for (uint64_t frame = 4; frame <= 1000; frame++) {
        note(&header.painted, frame, frame * 1000);
    }
    CHECK(tfx_frame_painted_by(&header, 990500) == 990);
    /* too long ago: the oldest one the program cannot be writing over */
    CHECK(tfx_frame_painted_by(&header, 1) == 1000 - TFX_MOMENTS + 2);
}

int main(void) {
    test_painting_calls();
    test_frame_painted_by();
    test_stores();
    test_blocks();
    test_frame_marker();
    return check_exit_code();
}
