/*
 * tests/dos_session_tool.c — runs a debugging session for tests/test_core_dos_session.py,
 * which runs the same commands on the Python session and compares the printed lines.
 *
 *     dos_session_tool SCRIPT
 *
 * The script has one command a line; text fields are in hex ("-" = empty), numbers decimal.
 * First the source map, built from the project's NASM units by dos/program:
 *     program com|exe UNITS        UNITS is a JSON file [{source, cwd, format, defines,
 *                                  include_dirs, nasm}, ...]
 * then:
 *     session PROGRAM ROOT        start the session; prints the stop
 *     cont | stepi | nexti | finish | step | next | rstepi | rstep | rcont     print the stop
 *     break LOCATION | delete NUMBERS | watch EXPRESSION KIND | unwatch ID
 *     intbreak N AH | keys TEXT KEY | eval EXPRESSION | regs | backtrace | stack
 *     history LIMIT | explain | disasm START END | output
 * A failure prints "erro: " and the message.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "base/json.h"
#include "dos/program.h"
#include "dos/session.h"

static DosSession session;
static bool session_started;
static Arena arena;
static DosProgram program;
static bool has_program;
static StrBuilder output;

static Str from_hex(Str hex) {
    if (str_equal(hex, STR_LIT("-"))) {
        return STR_LIT("");
    }
    char *bytes = arena_alloc(&arena, hex.length / 2 + 1);
    for (size_t i = 0; i + 1 < hex.length; i += 2) {
        char pair[3] = { hex.data[i], hex.data[i + 1], '\0' };
        bytes[i / 2] = (char)strtol(pair, nullptr, 16);
    }
    return (Str){ bytes, hex.length / 2 };
}

static long long number(Str text) {
    return strtoll(str_to_cstr(&arena, text), nullptr, 10);
}

/* Text printed as one field: "-" when empty. */
static void print_field(Str text) {
    if (text.length == 0) {
        printf("-");
    } else {
        printf("%.*s", STR_PRINT(text));
    }
}

static void print_stop(const DosStop *stop) {
    printf("stop %s|%s|", stop->reason, stop->signal != nullptr ? stop->signal : "-");
    print_field(stop->meaning);
    if (stop->has_address) {
        printf("|%u|", stop->address);
    } else {
        printf("|-|");
    }
    print_field(stop->function);
    if (stop->has_exit_code) {
        printf("|%d", stop->exit_code);
    } else {
        printf("|-");
    }
    if (stop->breakpoint != 0) {
        printf("|%d", stop->breakpoint);
    } else {
        printf("|-");
    }
    printf("|%d|%s\n", stop->is_reverse, stop->fault_kind != nullptr ? stop->fault_kind : "-");
    if (stop->has_watch) {
        const DosWatchInfo *watch = &stop->watch;
        printf("  watch %d|%.*s|%u|%s|%.*s|%.*s|%.*s|", watch->id, STR_PRINT(watch->expression),
               watch->address, watch->is_read ? "r" : "w", STR_PRINT(watch->old_hex),
               STR_PRINT(watch->new_hex), STR_PRINT(watch->by));
        print_field(watch->instruction);
        printf("|%.*s\n", STR_PRINT(watch->text));
    }
    if (stop->has_reverse_watch) {
        printf("  reverse watch %d|%.*s|%.*s\n", stop->reverse_watch_id,
               STR_PRINT(stop->reverse_watch_expression), STR_PRINT(stop->reverse_watch_by));
    }
    if (stop->has_int_break) {
        printf("  intbreak %d|%d|%.*s\n", stop->int_number, stop->int_ah,
               STR_PRINT(stop->int_text));
    }
}

static void print_error(const Error *error) {
    printf("erro: %s\n", error->message);
}

static void on_output([[maybe_unused]] void *context, Str text) {
    str_builder_append(&output, text);
}

static Str json_string(const Value *object, const char *key) {
    const Value *value = value_object_get(object, str_from_cstr(key));
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

static void json_strings(const Value *object, const char *key, Vec *out) {
    const Value *array = value_object_get(object, str_from_cstr(key));
    for (size_t i = 0; array != nullptr && i < array->items.count; i++) {
        *(Str *)vec_push(out) = value_array_at(array, i)->string;
    }
}

static void load_program(bool is_exe, Str path) {
    Str text;
    Value *list;
    Error error;
    if (!file_read_all(&arena, path, &text, &error) || !json_parse(&arena, text, &list, &error)) {
        print_error(&error);
        return;
    }
    NasmUnit *units = arena_alloc(&arena, (list->items.count + 1) * sizeof *units);
    for (size_t i = 0; i < list->items.count; i++) {
        const Value *item = value_array_at(list, i);
        nasm_unit_init(&units[i], &arena);
        units[i].source = json_string(item, "source");
        units[i].cwd = json_string(item, "cwd");
        units[i].format = json_string(item, "format");
        units[i].nasm = json_string(item, "nasm");
        json_strings(item, "defines", &units[i].defines);
        json_strings(item, "include_dirs", &units[i].include_dirs);
    }
    has_program = dos_program_load(&arena, units, list->items.count, is_exe, &program, &error);
    if (!has_program) {
        print_error(&error);
    }
}

static void start_session(Str program_path, Str root) {
    Error error;
    if (!dos_session_init(&session, program_path, STR_LIT(""), STR_LIT(""),
                          has_program ? &program.map : nullptr, root, false, &error)) {
        print_error(&error);
        return;
    }
    session.events = (DosSessionEvents){ .output = on_output };
    if (has_program) {
        session.symbol_context = &program;
        session.symbol_size = dos_program_symbol_size;
    }
    session_started = true;
    DosStop stop;
    if (dos_session_start(&session, &stop, &error)) {
        print_stop(&stop);
    } else {
        print_error(&error);
    }
}

typedef bool (*Motion)(DosSession *session, DosStop *stop, Error *error);

static bool step_into(DosSession *s, DosStop *stop, Error *error) {
    return dos_session_step_line(s, true, 20000, stop, error);
}

static bool step_over(DosSession *s, DosStop *stop, Error *error) {
    return dos_session_step_line(s, false, 20000, stop, error);
}

static const struct {
    const char *name;
    Motion motion;
} MOTIONS[] = {
    { "cont", dos_session_continue },
    { "stepi", dos_session_step_instruction },
    { "nexti", dos_session_next_instruction },
    { "finish", dos_session_finish },
    { "step", step_into },
    { "next", step_over },
    { "rstepi", dos_session_reverse_step_instruction },
    { "rstep", dos_session_reverse_step_line },
    { "rcont", dos_session_reverse_continue },
};

static void print_line_place(const NasmSourceLine *line) {
    if (line != nullptr) {
        printf("%d", line->line);
    } else {
        printf("-");
    }
}

static void show_state(Str word, const Str *fields, int count) {
    Error error;
    if (str_equal(word, STR_LIT("regs"))) {
        int names_count;
        const char *const *names = dos_session_register_names(&session, &names_count);
        printf("regs");
        for (int i = 0; i < names_count; i++) {
            uint32_t value = 0;
            [[maybe_unused]] bool found = dos_session_register(&session, str_from_cstr(names[i]),
                                                               &value);
            printf(" %s=%u", names[i], value);
        }
        printf("\n");
    } else if (str_equal(word, STR_LIT("backtrace"))) {
        Vec frames;
        if (!dos_session_backtrace(&session, &arena, 64, &frames, &error)) {
            print_error(&error);
            return;
        }
        for (size_t i = 0; i < frames.count; i++) {
            const DosFrame *frame = vec_at(&frames, i);
            printf("frame %d|%u|", frame->level, frame->address);
            print_field(frame->function);
            printf("|");
            print_line_place(frame->line);
            printf("\n");
        }
    } else if (str_equal(word, STR_LIT("stack"))) {
        Vec words;
        if (!dos_session_stack_words(&session, &arena, 24, &words, &error)) {
            print_error(&error);
            return;
        }
        for (size_t i = 0; i < words.count; i++) {
            const DosStackWord *entry = vec_at(&words, i);
            printf("word %u|%.*s|%u|", entry->address, STR_PRINT(entry->seg_off), entry->value);
            print_field(entry->note);
            printf("\n");
        }
    } else if (str_equal(word, STR_LIT("history")) && count >= 2) {
        Vec items;
        size_t size;
        size_t capacity;
        if (!dos_session_history(&session, &arena, (size_t)number(fields[1]), &items, &size,
                                 &capacity, &error)) {
            print_error(&error);
            return;
        }
        printf("history %zu %zu\n", size, capacity);
        for (size_t i = 0; i < items.count; i++) {
            const DosHistoryItem *item = vec_at(&items, i);
            printf("  %u|%.*s|%.*s|", item->address, STR_PRINT(item->seg_off),
                   STR_PRINT(item->text));
            print_field(item->source);
            printf("\n");
        }
    } else if (str_equal(word, STR_LIT("explain"))) {
        DosExplanation explanation;
        if (!dos_session_explain(&session, &arena, &explanation, &error)) {
            print_error(&error);
            return;
        }
        printf("explain %.*s|%u|%.*s\n%.*s\n", STR_PRINT(explanation.cause), explanation.address,
               STR_PRINT(explanation.instruction), STR_PRINT(explanation.text));
    } else if (str_equal(word, STR_LIT("disasm")) && count >= 3) {
        Vec lines;
        if (!dos_session_disassemble(&session, &arena, (uint32_t)number(fields[1]),
                                     (uint32_t)number(fields[2]), &lines, &error)) {
            print_error(&error);
            return;
        }
        for (size_t i = 0; i < lines.count; i++) {
            const DosDisassemblyLine *line = vec_at(&lines, i);
            printf("disasm %u %.*s\n", line->address, STR_PRINT(line->text));
        }
    } else if (str_equal(word, STR_LIT("output"))) {
        printf("output ");
        print_field(str_builder_result(&output));
        printf("\n");
    }
}

static void run_command(const Str *fields, int count) {
    Str word = fields[0];
    Error error;
    int id;
    for (size_t i = 0; i < sizeof MOTIONS / sizeof *MOTIONS; i++) {
        if (str_equal(word, str_from_cstr(MOTIONS[i].name))) {
            DosStop stop;
            if (MOTIONS[i].motion(&session, &stop, &error)) {
                print_stop(&stop);
            } else {
                print_error(&error);
            }
            return;
        }
    }
    if (str_equal(word, STR_LIT("program")) && count >= 3) {
        load_program(str_equal(fields[1], STR_LIT("exe")), from_hex(fields[2]));
    } else if (str_equal(word, STR_LIT("session")) && count >= 3) {
        start_session(from_hex(fields[1]), from_hex(fields[2]));
    } else if (str_equal(word, STR_LIT("break")) && count >= 2) {
        if (dos_session_break_insert(&session, from_hex(fields[1]), &id, &error)) {
            printf("break %d\n", id);
        } else {
            print_error(&error);
        }
    } else if (str_equal(word, STR_LIT("delete")) && count >= 2) {
        dos_session_break_delete(&session, from_hex(fields[1]));
    } else if (str_equal(word, STR_LIT("watch")) && count >= 3) {
        if (dos_session_watch(&session, from_hex(fields[1]), from_hex(fields[2]), &id, &error)) {
            printf("watch %d\n", id);
        } else {
            print_error(&error);
        }
    } else if (str_equal(word, STR_LIT("unwatch")) && count >= 2) {
        dos_session_watch_delete(&session, (int)number(fields[1]));
    } else if (str_equal(word, STR_LIT("intbreak")) && count >= 3) {
        if (dos_session_int_break(&session, (int)number(fields[1]), (int)number(fields[2]), &id,
                                  &error)) {
            printf("intbreak %d\n", id);
        } else {
            print_error(&error);
        }
    } else if (str_equal(word, STR_LIT("keys")) && count >= 3) {
        if (!dos_session_feed_keys(&session, from_hex(fields[1]), from_hex(fields[2]), &error)) {
            print_error(&error);
        }
    } else if (str_equal(word, STR_LIT("eval")) && count >= 2) {
        Str value;
        if (dos_session_evaluate(&session, &arena, from_hex(fields[1]), &value, &error)) {
            printf("eval %.*s\n", STR_PRINT(value));
        } else {
            print_error(&error);
        }
    } else {
        show_state(word, fields, count);
    }
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "uso: dos_session_tool ROTEIRO\n");
        return 2;
    }
    arena_init(&arena, 1 << 20);
    str_builder_init(&output, &arena);
    Str script;
    Error error;
    if (!file_read_all(&arena, str_from_cstr(argv[1]), &script, &error)) {
        print_error(&error);
        return 1;
    }
    size_t at = 0;
    while (at < script.length) {
        size_t end = at;
        while (end < script.length && script.data[end] != '\n') {
            end += 1;
        }
        Str fields[16];
        int count = 0;
        size_t field = at;
        while (field < end && count < 16) {
            while (field < end && (script.data[field] == ' ' || script.data[field] == '\r')) {
                field += 1;
            }
            size_t start = field;
            while (field < end && script.data[field] != ' ' && script.data[field] != '\r') {
                field += 1;
            }
            if (field > start) {
                fields[count++] = str_slice(script, start, field);
            }
        }
        if (count > 0) {
            run_command(fields, count);
        }
        at = end + 1;
    }
    fflush(stdout);
    if (session_started) {
        dos_session_close(&session);
        dos_session_free(&session);
    }
    arena_free(&arena);
    return 0;
}
