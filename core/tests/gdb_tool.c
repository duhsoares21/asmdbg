/*
 * tests/gdb_tool.c — the C side of tests/test_core_gdb.py, which runs the same inputs through
 * the Python version and compares the outputs:
 *
 *     gdb_tool mi FILE          each line of gdb output parsed: a JSON record or "null"
 *     gdb_tool object FILE      the sections and symbols of a COFF or ELF64 object
 *     gdb_tool listing FILE     the lines of a NASM listing with their bytes
 *     gdb_tool session FILE     runs a script against a gdb session, one command a line:
 *         open PROGRAM [CONFIG]       start   run   cont   stepi   nexti   finish
 *         console PROGRAM HOST        open with a console of its own held by HOST
 *         stepline 0|1   finishasm   break LOCATION   delete NUMBER   regs   bt   fullbt
 *         explain   align   output   libraries   close
 *     Addresses are not printed (they change from run to run); lines, functions, reasons
 *     and the stack alignment are.
 */
#include <stdio.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "analysis/project.h"
#include "base/json.h"
#include "gdb/aligncheck.h"
#include "gdb/explain.h"
#include "gdb/mi.h"
#include "gdb/session.h"
#include "nasm/listing.h"
#include "nasm/objfile.h"

static void print_str(Str text) {
    fwrite(text.data, 1, text.length, stdout);
}

static void print_mi(Arena *arena, Str text) {
    size_t at = 0;
    while (at < text.length) {
        size_t end = at;
        while (end < text.length && text.data[end] != '\n') {
            end += 1;
        }
        Str line = str_slice(text, at, end);
        at = end + 1;
        MiRecord record;
        if (!mi_parse_line(arena, line, &record)) {
            printf("null\n");
            continue;
        }
        Value *out = value_new_object(arena);
        value_object_set(out, STR_LIT("kind"), value_new_string(arena, mi_kind_name(record.kind)));
        value_object_set(out, STR_LIT("cls"), value_new_string(arena, record.class_name));
        value_object_set(out, STR_LIT("token"), record.has_token
                                                    ? value_new_unsigned(arena, record.token)
                                                    : value_new_null(arena));
        value_object_set(out, STR_LIT("data"), record.data);
        value_object_set(out, STR_LIT("text"), value_new_string(arena, record.text));
        StrBuilder json;
        str_builder_init(&json, arena);
        json_write(&json, out, 0);
        print_str(str_builder_result(&json));
        printf("\n");
    }
}

static bool print_object(Arena *arena, Str data) {
    NasmObject object;
    Error error;
    if (!nasm_object_read(arena, data, &object, &error)) {
        printf("error %s\n", error.message);
        return true;
    }
    for (size_t i = 0; i < object.sections.count; i++) {
        const NasmObjectSection *section = vec_at(&object.sections, i);
        printf("section %.*s %llu\n", STR_PRINT(section->name), (unsigned long long)section->size);
    }
    for (size_t i = 0; i < object.symbols.count; i++) {
        const NasmObjectSymbol *symbol = vec_at(&object.symbols, i);
        printf("symbol %.*s %.*s %llu %d\n", STR_PRINT(symbol->name), STR_PRINT(symbol->section),
               (unsigned long long)symbol->value, symbol->is_global);
    }
    return true;
}

static void print_listing(Arena *arena, Str text) {
    Vec lines = nasm_listing_parse(arena, text);
    for (size_t i = 0; i < lines.count; i++) {
        const NasmListingLine *line = vec_at(&lines, i);
        printf("%d %llu %llu", line->line, (unsigned long long)line->offset,
               (unsigned long long)line->size);
        if (line->code == nullptr) {
            printf(" -");
        } else {
            printf(" ");
            for (uint64_t k = 0; k < line->size; k++) {
                if (line->code[k] < 0) {
                    printf("..");
                } else {
                    printf("%02x", line->code[k]);
                }
            }
        }
        printf("\n");
    }
}


/* ------------------------------------------------------------------ session scripts */

typedef struct {
    Arena *arena;
    Project project;
    bool is_open;
    GdbSession session;
} Script;

static void print_line_of(const NasmSourceLine *line) {
    if (line == nullptr) {
        printf(" -");
    } else {
        printf(" %.*s:%d", STR_PRINT(file_name_of(line->file)), line->line);
    }
}

static void print_stop(Script *script, const GdbStop *stop) {
    printf("stop %.*s", STR_PRINT(stop->reason));
    if (stop->signal.length > 0) {
        printf(" %.*s", STR_PRINT(stop->signal));
    }
    if (stop->has_exit_code) {
        printf(" code=%lld", (long long)stop->exit_code);
    }
    if (stop->breakpoint.length > 0) {
        printf(" bkpt=%.*s", STR_PRINT(stop->breakpoint));
    }
    if (stop->has_address) {
        print_line_of(gdb_session_asm_line(&script->session, stop->address));
    }
    printf(" crashed=%d exited=%d\n", gdb_stop_crashed(stop), gdb_stop_exited(stop));
}

static void print_frames(const Vec *frames) {
    for (size_t i = 0; i < frames->count; i++) {
        const GdbFrame *frame = vec_at(frames, i);
        printf("frame %d %.*s", frame->level, STR_PRINT(frame->function));
        print_line_of(frame->asm_line);
        printf(" %.*s:%d\n", STR_PRINT(file_name_of(frame->file)), frame->line);
    }
}

/* Addresses in texts change from run to run: each 0x... becomes 0xADDR. */
static void print_without_addresses(Str text) {
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == '0' && i + 2 < text.length && text.data[i + 1] == 'x') {
            size_t end = i + 2;
            while (end < text.length && ((text.data[end] >= '0' && text.data[end] <= '9')
                                         || (text.data[end] >= 'a' && text.data[end] <= 'f'))) {
                end += 1;
            }
            if (end > i + 2) {
                printf("0xADDR");
                i = end - 1;
                continue;
            }
        }
        putchar(text.data[i]);
    }
}

static void run_script_line(Script *script, Str line) {
    Arena *arena = script->arena;
    Str words[4] = { 0 };
    size_t count = 0;
    for (size_t at = 0; at < line.length && count < 4;) {
        while (at < line.length && line.data[at] == ' ') {
            at += 1;
        }
        size_t start = at;
        while (at < line.length && (line.data[at] != ' ' || count == 3)) {
            at += 1;
        }
        if (at > start) {
            words[count++] = str_slice(line, start, at);
        }
    }
    if (count == 0) {
        return;
    }
    Str command = words[0];
    Error error = { 0 };
    GdbStop stop;
    bool ok = true;
    printf("> %.*s\n", STR_PRINT(line));
    fflush(stdout);
    if (str_equal(command, STR_LIT("open"))) {
        bool has_project = count > 2;
        if (has_project && !project_load(arena, words[2], (Str){ 0 }, &script->project, &error)) {
            printf("error %s\n", error.message);
            return;
        }
        GdbSessionOptions options = { .program = words[1],
                                      .project = has_project ? &script->project : nullptr };
        vec_init(&options.arguments, arena, sizeof(Str));
        ok = gdb_session_open(&script->session, &options, &error);
        script->is_open = ok;
    } else if (str_equal(command, STR_LIT("console"))) {
        GdbSessionOptions options = { .program = words[1], .new_console = true,
                                      .console_host = words[2] };
        vec_init(&options.arguments, arena, sizeof(Str));
        ok = gdb_session_open(&script->session, &options, &error);
        script->is_open = ok;
    } else if (str_equal(command, STR_LIT("holder"))) {
        printf("holder %d\n", script->session.has_console_holder);
    } else if (str_equal(command, STR_LIT("start"))) {
        ok = gdb_session_start(&script->session, arena, 60.0, &stop, &error);
        if (ok) {
            print_stop(script, &stop);
        }
    } else if (str_equal(command, STR_LIT("run"))) {
        ok = gdb_session_run(&script->session, arena, 60.0, &stop, &error);
        if (ok) {
            print_stop(script, &stop);
        }
    } else if (str_equal(command, STR_LIT("cont")) || str_equal(command, STR_LIT("stepi"))
               || str_equal(command, STR_LIT("nexti")) || str_equal(command, STR_LIT("finish"))) {
        GdbExecution what = str_equal(command, STR_LIT("cont")) ? GDB_CONTINUE
                            : str_equal(command, STR_LIT("stepi")) ? GDB_STEP_INSTRUCTION
                            : str_equal(command, STR_LIT("nexti")) ? GDB_NEXT_INSTRUCTION
                                                                   : GDB_FINISH;
        ok = gdb_session_execute(&script->session, arena, what, 60.0, &stop, &error);
        if (ok) {
            print_stop(script, &stop);
        }
    } else if (str_equal(command, STR_LIT("stepline"))) {
        ok = gdb_session_step_line(&script->session, arena, str_equal(words[1], STR_LIT("1")),
                                   60.0, &stop, &error);
        if (ok) {
            print_stop(script, &stop);
        }
    } else if (str_equal(command, STR_LIT("finishasm"))) {
        ok = gdb_session_finish_asm(&script->session, arena, 60.0, &stop, &error);
        if (ok) {
            print_stop(script, &stop);
        }
    } else if (str_equal(command, STR_LIT("break"))) {
        Str number;
        ok = gdb_session_break_insert(&script->session, arena, words[1], false, (Str){ 0 },
                                      &number, &error);
        if (ok) {
            printf("breakpoint %.*s\n", STR_PRINT(number));
        }
    } else if (str_equal(command, STR_LIT("delete"))) {
        ok = gdb_session_break_delete(&script->session, arena, words[1], &error);
    } else if (str_equal(command, STR_LIT("regs"))) {
        Vec registers;
        ok = gdb_session_registers(&script->session, arena, &registers, &error);
        uint64_t rsp;
        if (ok && gdb_register_value(&registers, "rsp", &rsp)) {
            printf("rsp mod 16 = %llu, %zu registers\n", (unsigned long long)(rsp % 16),
                   registers.count);
        }
    } else if (str_equal(command, STR_LIT("bt")) || str_equal(command, STR_LIT("fullbt"))) {
        Vec frames;
        ok = str_equal(command, STR_LIT("bt"))
                 ? gdb_session_backtrace(&script->session, arena, 64, &frames, &error)
                 : gdb_session_full_backtrace(&script->session, arena, 64, &frames, &error);
        if (ok) {
            print_frames(&frames);
        }
    } else if (str_equal(command, STR_LIT("explain"))) {
        GdbStop last;
        GdbExplanation explanation;
        ok = gdb_session_last_stop(&script->session, &last)
             && gdb_explain(&script->session, arena, &last, &explanation, &error);
        if (ok) {
            print_without_addresses(gdb_explanation_text(arena, &explanation));
            printf("cause %.*s\n", STR_PRINT(explanation.cause));
        }
    } else if (str_equal(command, STR_LIT("align"))) {
        GdbAlignmentChecker checker;
        ok = gdb_align_init(&checker, &script->session, arena, 3, &error)
             && gdb_align_run(&checker, arena, 60.0, &stop, &error);
        if (ok) {
            print_stop(script, &stop);
            print_without_addresses(gdb_align_report(arena, &checker));
        }
    } else if (str_equal(command, STR_LIT("output"))) {
        print_without_addresses(gdb_session_output(&script->session, arena));
    } else if (str_equal(command, STR_LIT("close"))) {
        if (script->is_open) {
            gdb_session_close(&script->session);
            script->is_open = false;
        }
    } else {
        printf("unknown command\n");
    }
    if (!ok) {
        printf("error ");
        print_without_addresses(str_from_cstr(error.message));
        printf("\n");
    }
    fflush(stdout);
}

static void run_session_script(Arena *arena, Str text) {
    Script script = { .arena = arena };
    size_t at = 0;
    while (at < text.length) {
        size_t end = at;
        while (end < text.length && text.data[end] != '\n') {
            end += 1;
        }
        Str line = str_trim(str_slice(text, at, end));
        at = end + 1;
        run_script_line(&script, line);
    }
    if (script.is_open) {
        gdb_session_close(&script.session);
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "uso: gdb_tool mi|object|listing|session ARQUIVO\n");
        return 2;
    }
    Arena arena;
    arena_init(&arena, 1 << 20);
    Str text;
    Error error;
    if (!file_read_all(&arena, str_from_cstr(argv[2]), &text, &error)) {
        fprintf(stderr, "%s\n", error.message);
        return 2;
    }
    if (strcmp(argv[1], "mi") == 0) {
        print_mi(&arena, text);
    } else if (strcmp(argv[1], "object") == 0) {
        print_object(&arena, text);
    } else if (strcmp(argv[1], "listing") == 0) {
        print_listing(&arena, text);
    } else if (strcmp(argv[1], "session") == 0) {
        run_session_script(&arena, text);
    } else {
        fprintf(stderr, "modo desconhecido: %s\n", argv[1]);
        return 2;
    }
    arena_free(&arena);
    return 0;
}
