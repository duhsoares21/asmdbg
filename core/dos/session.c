/*
 * dos/session.c — debugging a DOS program on the 8086 machine. See session.h.
 */
#include "dos/session.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "base/clock.h"
#include "base/file.h"
#include "dos/kernel.h"

/* ------------------------------------------------------------------ small helpers */

static Str path_file_name(Str path) {
    size_t start = path.length;
    while (start > 0 && path.data[start - 1] != '\\' && path.data[start - 1] != '/') {
        start -= 1;
    }
    return str_slice(path, start, path.length);
}

static bool is_absolute_path(Str path) {
    return (path.length >= 3 && path.data[1] == ':'
            && (path.data[2] == '\\' || path.data[2] == '/'))
           || (path.length >= 2 && (path.data[0] == '\\' || path.data[0] == '/')
               && (path.data[1] == '\\' || path.data[1] == '/'));
}

static char lower_ascii(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static Str lower_copy(Arena *arena, Str text) {
    char *lower = arena_alloc(arena, text.length + 1);
    for (size_t i = 0; i < text.length; i++) {
        lower[i] = lower_ascii(text.data[i]);
    }
    return (Str){ lower, text.length };
}

static int digit_value(char c) {
    c = lower_ascii(c);
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 10;
    }
    return 99;
}

/*
 * A whole number as Python's int(text, base) reads it, for base 0 (the prefix decides:
 * 0x, 0o, 0b or decimal, where a decimal may not start with 0) or 16 (an optional 0x).
 * Whitespace around it, a sign, and single underscores between digits are allowed.
 */
static bool parse_integer(Str text, int base, int64_t *value) {
    text = str_trim(text);
    size_t at = 0;
    bool negative = false;
    if (at < text.length && (text.data[at] == '+' || text.data[at] == '-')) {
        negative = text.data[at] == '-';
        at += 1;
    }
    size_t digits_start = at;
    bool prefixed = false;
    if (at + 1 < text.length && text.data[at] == '0') {
        char mark = lower_ascii(text.data[at + 1]);
        int prefix_base = mark == 'x' ? 16 : mark == 'o' ? 8 : mark == 'b' ? 2 : 0;
        if (prefix_base != 0 && (base == 0 || base == prefix_base)) {
            base = prefix_base;
            prefixed = true;
            at += 2;
        }
    }
    bool strict_decimal = base == 0;
    if (base == 0) {
        base = 10;
    }
    uint64_t result = 0;
    int digits = 0;
    bool only_zeros = true;
    bool after_underscore = prefixed;           /* "0x_1F" is allowed */
    bool previous_underscore = false;
    for (; at < text.length; at++) {
        char c = text.data[at];
        if (c == '_') {
            if (previous_underscore || (digits == 0 && !after_underscore)) {
                return false;
            }
            previous_underscore = true;
            continue;
        }
        int digit = digit_value(c);
        if (digit >= base) {
            return false;
        }
        if (result > (UINT64_MAX >> 1) / (uint64_t)base) {
            return false;                       /* too big for this program's purposes */
        }
        result = result * (uint64_t)base + (uint64_t)digit;
        only_zeros &= digit == 0;
        digits += 1;
        previous_underscore = false;
    }
    if (digits == 0 || previous_underscore) {
        return false;
    }
    if (strict_decimal && !prefixed && !only_zeros && text.data[digits_start] == '0') {
        return false;                           /* "010" is not a base-0 number */
    }
    *value = negative ? -(int64_t)result : (int64_t)result;
    return true;
}

[[gnu::format(printf, 2, 3)]]
static Str format(Arena *arena, const char *format_text, ...) {
    va_list arguments;
    va_start(arguments, format_text);
    char buffer[1024];
    int length = vsnprintf(buffer, sizeof buffer, format_text, arguments);
    va_end(arguments);
    if (length < 0) {
        return STR_LIT("");
    }
    size_t size = (size_t)length < sizeof buffer ? (size_t)length : sizeof buffer - 1;
    return str_copy(arena, (Str){ buffer, size });
}

static bool same_site(const DosSourceLine *a, const DosSourceLine *b) {
    return a != nullptr && b != nullptr && a->line == b->line && str_equal(a->file, b->file);
}

static bool require_machine(const DosSession *session, Error *error) {
    if (!session->has_machine) {
        error_set(error, "o programa nao esta em execucao");
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ output */

static void flush_output(DosSession *session) {
    mutex_lock(&session->output_lock);
    Str text = str_copy(&session->output_arena, str_builder_result(&session->pending_output));
    session->pending_output.length = 0;
    session->pending_characters = 0;
    mutex_unlock(&session->output_lock);
    if (text.length > 0 && session->events.output != nullptr) {
        session->events.output(session->events.context, text);
    }
}

static void on_output(void *context, Str text) {
    DosSession *session = context;
    mutex_lock(&session->output_lock);
    str_builder_append(&session->pending_output, text);
    session->pending_characters += 1;
    bool full = session->pending_characters >= 512;
    mutex_unlock(&session->output_lock);
    if (full || str_equal(text, STR_LIT("\n"))) {
        flush_output(session);
    }
}

static void on_waiting_input(void *context, bool waiting) {
    DosSession *session = context;
    flush_output(session);
    if (session->events.waiting_input != nullptr) {
        session->events.waiting_input(session->events.context, waiting);
    }
}

static void on_speaker(void *context, int frequency) {
    DosSession *session = context;
    if (session->events.speaker != nullptr) {
        session->events.speaker(session->events.context, frequency);
    }
}

/* While the program runs, its output is flushed every 0.1 s. */
static void flush_loop(void *argument) {
    DosSession *session = argument;
    bool running = true;
    while (running) {
        mutex_lock(&session->output_lock);
        if (session->flusher_running) {
            condition_wait(&session->run_finished, &session->output_lock, 0.1);
        }
        running = session->flusher_running;
        mutex_unlock(&session->output_lock);
        flush_output(session);
    }
}

/* ------------------------------------------------------------------ setting up */

bool dos_session_init(DosSession *session, Str program, Str args, Str cwd,
                      const DosSourceMap *source_map, Str project_root, bool timer,
                      Error *error) {
    memset(session, 0, offsetof(DosSession, machine));
    arena_init(&session->arena, 1 << 16);
    Arena *arena = &session->arena;
    session->program = file_full_path(arena, program);
    if (!file_exists(session->program)) {
        error_set(error, "%.*s nao existe: compile o projeto primeiro",
                  STR_PRINT(path_file_name(session->program)));
        arena_free(arena);
        return false;
    }
    /* The program's folder, without the separator unless it is a drive's root ("C:\"). */
    size_t folder_length = session->program.length - path_file_name(session->program).length;
    if (folder_length > 3) {
        folder_length -= 1;
    }
    Str folder = str_slice(session->program, 0, folder_length);
    session->cwd = cwd.length > 0 ? file_full_path(arena, cwd) : folder;
    session->args = str_copy(arena, args);
    session->project_root = str_copy(arena, project_root);
    session->timer = timer;
    session->source_map = source_map;
    session->has_machine = false;
    session->has_last_stop = false;
    session->has_last_fault = false;
    atomic_store(&session->state, DOS_SESSION_IDLE);
    session->flusher_running = false;
    session->pending_characters = 0;
    vec_init(&session->breakpoints, arena, sizeof(DosSessionBreakpoint));
    vec_init(&session->watches, arena, sizeof(DosSessionWatch));
    vec_init(&session->int_breaks, arena, sizeof(DosSessionIntBreak));
    session->next_breakpoint = 1;
    session->next_watch = 1;
    mutex_init(&session->output_lock);
    condition_init(&session->run_finished);
    arena_init(&session->output_arena, 1 << 16);
    str_builder_init(&session->pending_output, &session->output_arena);
    return true;
}

void dos_session_free(DosSession *session) {
    if (session->has_machine) {
        dos_machine_free(&session->machine);
        session->has_machine = false;
    }
    arena_free(&session->output_arena);
    arena_free(&session->arena);
}

static void sync_breakpoints(DosSession *session) {
    if (!session->has_machine) {
        return;
    }
    dos_machine_clear_breakpoints(&session->machine);
    for (size_t i = 0; i < session->breakpoints.count; i++) {
        const DosSessionBreakpoint *breakpoint = vec_at(&session->breakpoints, i);
        for (size_t j = 0; j < breakpoint->addresses.count; j++) {
            dos_machine_set_breakpoint(&session->machine,
                                       *(uint32_t *)vec_at(&breakpoint->addresses, j), true);
        }
    }
}

static void sync_watches(DosSession *session) {
    if (!session->has_machine) {
        return;
    }
    DosWatch watches[DOS_MAX_WATCHES];
    int count = 0;
    for (size_t i = 0; i < session->watches.count && count < DOS_MAX_WATCHES; i++) {
        const DosSessionWatch *watch = vec_at(&session->watches, i);
        DosWatchKind kind = str_equal(watch->kind, STR_LIT("write"))  ? DOS_WATCH_WRITE
                            : str_equal(watch->kind, STR_LIT("read")) ? DOS_WATCH_READ
                                                                      : DOS_WATCH_READ_WRITE;
        watches[count++] = (DosWatch){ watch->id, watch->start, watch->size, kind };
    }
    dos_machine_set_watches(&session->machine, watches, count);
    DosIntBreak breaks[DOS_MAX_INT_BREAKS];
    count = 0;
    for (size_t i = 0; i < session->int_breaks.count && count < DOS_MAX_INT_BREAKS; i++) {
        const DosSessionIntBreak *int_break = vec_at(&session->int_breaks, i);
        breaks[count++] = (DosIntBreak){ int_break->number, int_break->ah };
    }
    dos_machine_set_int_breaks(&session->machine, breaks, count);
}

bool dos_session_start(DosSession *session, DosStop *stop, Error *error) {
    DosMachine *machine = &session->machine;
    if (session->has_machine) {
        dos_machine_free(machine);
    }
    dos_machine_init(machine, session->cwd, session->timer, true);
    session->has_machine = true;
    if (!dos_machine_load_program_file(machine, session->program, session->args, error)) {
        dos_machine_free(machine);
        session->has_machine = false;
        return false;
    }
    machine->events = (DosMachineEvents){ session, on_output, on_waiting_input, on_speaker };
    Error ignored;
    [[maybe_unused]] bool speed_set = dos_machine_set_speed(machine, session->speed, &ignored);
    dos_machine_enable_history(machine, DOS_HISTORY_DEFAULT);
    sync_watches(session);
    atomic_store(&session->state, DOS_SESSION_STOPPED);
    sync_breakpoints(session);
    *stop = (DosStop){
        .reason = "breakpoint-hit",
        .has_address = true,
        .address = dos_machine_pc(machine),
        .function = STR_LIT("start"),
    };
    session->last_stop = *stop;
    session->has_last_stop = true;
    return true;
}

/* ------------------------------------------------------------------ stops */

const DosSourceLine *dos_session_asm_line(const DosSession *session, uint64_t address) {
    return session->source_map != nullptr ? dos_srcmap_lookup(session->source_map, address)
                                          : nullptr;
}

static Str function_at(const DosSession *session, uint64_t address) {
    return session->source_map != nullptr ? dos_srcmap_symbol_at(session->source_map, address)
                                          : STR_LIT("");
}

static int breakpoint_at(const DosSession *session, uint32_t address) {
    for (size_t i = 0; i < session->breakpoints.count; i++) {
        const DosSessionBreakpoint *breakpoint = vec_at(&session->breakpoints, i);
        for (size_t j = 0; j < breakpoint->addresses.count; j++) {
            if (*(uint32_t *)vec_at(&breakpoint->addresses, j) == address) {
                return breakpoint->id;
            }
        }
    }
    return 0;
}

Str dos_session_seg_off(DosSession *session, uint32_t linear) {
    if (session->has_machine) {
        uint32_t cs = session->machine.cpu.segments[DOS_CS];
        if (linear >= cs << 4 && linear - (cs << 4) < 0x10000) {
            return format(&session->arena, "%04X:%04X", cs, linear - (cs << 4));
        }
    }
    return format(&session->arena, "%04X:%04X", linear >> 4, linear & 0xF);
}

/* "main.asm:12" for an instruction with a source line, "CS:IP" otherwise. */
static Str where(DosSession *session, uint16_t cs, uint16_t ip) {
    const DosSourceLine *line = dos_session_asm_line(session, ((uint32_t)(cs << 4) + ip) & 0xFFFFF);
    if (line != nullptr) {
        return format(&session->arena, "%.*s:%d", STR_PRINT(path_file_name(line->file)),
                      line->line);
    }
    return format(&session->arena, "%04X:%04X", cs, ip);
}

static const DosSessionWatch *find_watch(const DosSession *session, int id) {
    for (size_t i = 0; i < session->watches.count; i++) {
        const DosSessionWatch *watch = vec_at(&session->watches, i);
        if (watch->id == id) {
            return watch;
        }
    }
    return nullptr;
}

/* A value the way the watch panel shows it: a number for 1, 2 or 4 bytes, else bytes. */
static void append_watched(StrBuilder *out, const uint8_t *bytes, size_t size) {
    if (size == 1 || size == 2 || size == 4) {
        uint32_t value = 0;
        for (size_t i = 0; i < size; i++) {
            value |= (uint32_t)bytes[i] << (8 * i);
        }
        str_builder_append_format(out, "%0*Xh", (int)size * 2, value);
        return;
    }
    for (size_t i = 0; i < size && i < 16; i++) {
        str_builder_append_format(out, i == 0 ? "%02x" : " %02x", bytes[i]);
    }
    if (size > 16) {
        str_builder_append(out, STR_LIT(" ..."));
    }
}

static Str hex_bytes(Arena *arena, const uint8_t *bytes, size_t size) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = 0; i < size; i++) {
        str_builder_append_format(&out, "%02x", bytes[i]);
    }
    return str_builder_result(&out);
}

/* What a watchpoint hit means: the old and new values and who accessed them. The machine
   keeps at most DOS_WATCH_OLD_CAPACITY old bytes of a larger watch. */
static DosWatchInfo watch_info(DosSession *session) {
    DosMachine *machine = &session->machine;
    Arena *arena = &session->arena;
    const DosWatchHit *hit = &machine->watch_hit;
    const DosSessionWatch *watch = find_watch(session, hit->id);
    DosSessionWatch unknown = { hit->id, hit->address, hit->size, STR_LIT("write"), STR_LIT("?") };
    if (watch == nullptr) {
        watch = &unknown;
    }
    size_t old_size = hit->size < DOS_WATCH_OLD_CAPACITY ? hit->size : DOS_WATCH_OLD_CAPACITY;
    uint8_t *now = arena_alloc(arena, watch->size + 1);
    size_t new_size = dos_machine_read(machine, watch->start, now, watch->size);

    DosWatchInfo info = { .id = hit->id, .expression = watch->expression,
                          .address = hit->address, .is_read = hit->is_read,
                          .by = STR_LIT("?"), .instruction = STR_LIT("") };
    uint16_t cs;
    uint16_t ip;
    if (dos_machine_history_at(machine, 1, &cs, &ip)) {
        info.by = where(session, cs, ip);
        uint32_t linear = ((uint32_t)(cs << 4) + ip) & 0xFFFFF;
        const DosSourceLine *line = dos_session_asm_line(session, linear);
        if (line != nullptr) {
            Str code = line->text;
            size_t semicolon;
            if (str_find(code, STR_LIT(";"), &semicolon)) {
                code = str_slice(code, 0, semicolon);
            }
            info.instruction = str_copy(arena, str_trim(code));
        } else {
            DosInstruction instruction;
            Error ignored;
            if (dos_session_instruction_at(session, linear, &instruction, &ignored)) {
                info.instruction = str_copy(arena, str_from_cstr(instruction.text));
            }
        }
    }
    info.old_hex = hex_bytes(arena, hit->old, old_size);
    info.new_hex = hex_bytes(arena, now, new_size);

    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text, "%.*s (%.*s, %u bytes): ", STR_PRINT(watch->expression),
                              STR_PRINT(dos_session_seg_off(session, watch->start)), watch->size);
    if (hit->is_read) {
        str_builder_append(&text, STR_LIT("valor "));
        append_watched(&text, now, new_size);
    } else {
        append_watched(&text, hit->old, old_size);
        str_builder_append(&text, STR_LIT(" -> "));
        append_watched(&text, now, new_size);
    }
    str_builder_append_format(&text, "; %s: %.*s", hit->is_read ? "leu" : "escreveu",
                              STR_PRINT(info.by));
    if (info.instruction.length > 0) {
        str_builder_append_format(&text, " (%.*s)", STR_PRINT(info.instruction));
    }
    info.text = str_builder_result(&text);
    return info;
}

static void remember(DosSession *session, const DosStop *stop) {
    session->last_stop = *stop;
    session->has_last_stop = true;
}

static DosStop stop_from(DosSession *session, const DosRunStop *run_stop) {
    DosMachine *machine = &session->machine;
    uint32_t pc = dos_machine_pc(machine);
    DosStop stop = { .has_address = true, .address = pc, .function = function_at(session, pc) };
    session->has_last_fault = false;
    switch (run_stop->reason) {
    case DOS_STOP_EXITED:
        atomic_store(&session->state, DOS_SESSION_EXITED);
        stop = (DosStop){
            .reason = run_stop->exit_code == 0 ? "exited-normally" : "exited",
            .meaning = str_copy(&session->arena, str_from_cstr(run_stop->message)),
            .has_exit_code = true,
            .exit_code = run_stop->exit_code,
        };
        break;
    case DOS_STOP_BREAKPOINT:
        stop.reason = "breakpoint-hit";
        stop.breakpoint = breakpoint_at(session, pc);
        break;
    case DOS_STOP_STEP:
        stop.reason = "end-stepping-range";
        break;
    case DOS_STOP_FAULT: {
        session->last_fault = *run_stop;
        session->has_last_fault = true;
        bool arithmetic = strcmp(run_stop->fault_kind, "divide") == 0
                          || strcmp(run_stop->fault_kind, "overflow") == 0;
        stop.reason = "signal-received";
        stop.signal = arithmetic ? "SIGFPE" : "SIGILL";
        stop.meaning = str_copy(&session->arena, str_from_cstr(run_stop->message));
        stop.fault_kind = run_stop->fault_kind;
        break;
    }
    case DOS_STOP_WATCH:
        stop.reason = "watchpoint-trigger";
        stop.has_watch = true;
        stop.watch = watch_info(session);
        stop.meaning = stop.watch.text;
        break;
    case DOS_STOP_INTBREAK: {
        const DosIntBreak *hit = &machine->int_hit;
        uint8_t ah = hit->ah >= 0 ? (uint8_t)hit->ah : dos_cpu_reg8(&machine->cpu, 4);
        stop.reason = "breakpoint-hit";
        stop.has_int_break = true;
        stop.int_number = hit->number;
        stop.int_ah = hit->ah;
        stop.int_text = format(&session->arena, hit->ah >= 0 ? "INT %02Xh com AH=%02Xh"
                                                             : "INT %02Xh (AH=%02Xh)",
                               hit->number, ah);
        stop.meaning = stop.int_text;
        break;
    }
    case DOS_STOP_INT3:
        stop.reason = "signal-received";
        stop.signal = "SIGTRAP";
        stop.meaning = STR_LIT("int3 (ponto de parada no codigo)");
        break;
    case DOS_STOP_INTERRUPTED:
    case DOS_STOP_INPUT:
        stop.reason = "signal-received";
        stop.signal = "SIGINT";
        stop.meaning = STR_LIT("pausado");
        break;
    }
    remember(session, &stop);
    return stop;
}

/* ------------------------------------------------------------------ running */

static bool run(DosSession *session, uint64_t limit, DosRunUntil until, DosStop *stop,
                Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    if (atomic_load(&session->state) == DOS_SESSION_EXITED) {
        error_set(error, "o programa terminou; use Executar para reiniciar");
        return false;
    }
    DosMachine *machine = &session->machine;
    atomic_store(&session->state, DOS_SESSION_RUNNING);
    if (session->events.running != nullptr) {
        session->events.running(session->events.context);
    }
    session->flusher_running = true;
    thread_start(&session->flusher, flush_loop, session);
    if (dos_machine_speaker_frequency(machine) != 0) {
        on_speaker(session, dos_machine_speaker_frequency(machine));
    }
    DosRunStop run_stop = dos_machine_run(machine, limit, true, until);

    atomic_store(&session->state, DOS_SESSION_STOPPED);
    mutex_lock(&session->output_lock);
    session->flusher_running = false;
    condition_wake_all(&session->run_finished);
    mutex_unlock(&session->output_lock);
    thread_join(&session->flusher);
    flush_output(session);
    if (dos_machine_speaker_frequency(machine) != 0) {
        on_speaker(session, 0);                 /* stopped: the speaker is silent */
    }
    *stop = stop_from(session, &run_stop);
    return true;
}

static const DosRunUntil NO_CONDITION = { 0 };

bool dos_session_continue(DosSession *session, DosStop *stop, Error *error) {
    return run(session, 0, NO_CONDITION, stop, error);
}

bool dos_session_step_instruction(DosSession *session, DosStop *stop, Error *error) {
    return run(session, 1, NO_CONDITION, stop, error);
}

typedef struct {
    const DosCpu *cpu;
    uint16_t cs;
    uint16_t ip;
    uint16_t sp;
} StepOver;

static bool back_after_call(void *context) {
    const StepOver *over = context;
    return over->cpu->ip == over->ip && over->cpu->segments[DOS_CS] == over->cs
           && dos_cpu_reg16(over->cpu, DOS_SP) >= over->sp;
}

bool dos_session_next_instruction(DosSession *session, DosStop *stop, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    const DosCpu *cpu = &session->machine.cpu;
    DosInstruction instruction;
    if (!dos_session_instruction_at(session, dos_machine_pc(&session->machine), &instruction,
                                    error)) {
        return false;
    }
    if (instruction.kind != DOS_INSTRUCTION_CALL && instruction.kind != DOS_INSTRUCTION_INT) {
        return dos_session_step_instruction(session, stop, error);
    }
    StepOver over = { cpu, cpu->segments[DOS_CS], (uint16_t)(cpu->ip + instruction.length),
                      dos_cpu_reg16(cpu, DOS_SP) };
    return run(session, 0, (DosRunUntil){ &over, back_after_call }, stop, error);
}

typedef struct {
    const DosCpu *cpu;
    uint16_t sp;
} Finish;

static bool returned_above(void *context) {
    const Finish *finish = context;
    uint8_t opcode = finish->cpu->last_opcode;
    bool is_return = opcode == 0xC3 || opcode == 0xC2 || opcode == 0xCB || opcode == 0xCA
                     || opcode == 0xCF;
    return is_return && dos_cpu_reg16(finish->cpu, DOS_SP) > finish->sp;
}

bool dos_session_finish(DosSession *session, DosStop *stop, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    Finish finish = { &session->machine.cpu, dos_cpu_reg16(&session->machine.cpu, DOS_SP) };
    return run(session, 0, (DosRunUntil){ &finish, returned_above }, stop, error);
}

static bool step_once(DosSession *session, bool into, DosStop *stop, Error *error) {
    return into ? dos_session_step_instruction(session, stop, error)
                : dos_session_next_instruction(session, stop, error);
}

bool dos_session_step_line(DosSession *session, bool into, int max_steps, DosStop *stop,
                           Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    const DosSourceLine *current = dos_session_asm_line(session,
                                                        dos_machine_pc(&session->machine));
    if (current == nullptr) {
        return step_once(session, into, stop, error);
    }
    *stop = (DosStop){ .reason = "end-stepping-range" };
    for (int i = 0; i < max_steps; i++) {
        if (!step_once(session, into, stop, error)) {
            return false;
        }
        if (strcmp(stop->reason, "end-stepping-range") != 0) {
            return true;
        }
        const DosSourceLine *line = dos_session_asm_line(session,
                                                         dos_machine_pc(&session->machine));
        if (!same_site(line, current)) {
            return true;
        }
    }
    return true;
}

bool dos_session_breakpoint_stop(DosSession *session, const DosStop *stop, DosStop *hit) {
    int id = stop->has_address ? breakpoint_at(session, stop->address) : 0;
    if (id == 0) {
        return false;
    }
    *hit = (DosStop){ .reason = "breakpoint-hit", .has_address = true, .address = stop->address,
                      .function = stop->function, .breakpoint = id };
    remember(session, hit);
    return true;
}

void dos_session_interrupt(DosSession *session) {
    if (session->has_machine) {
        dos_machine_interrupt(&session->machine);
    }
}

void dos_session_kill(DosSession *session) {
    dos_session_interrupt(session);
    atomic_store(&session->state, DOS_SESSION_EXITED);
}

void dos_session_close(DosSession *session) {
    dos_session_interrupt(session);
    if (session->has_machine) {
        dos_kernel_close_files(&session->machine);
    }
    atomic_store(&session->state, DOS_SESSION_EXITED);
}

bool dos_session_feed_keys(DosSession *session, Str text, Str key, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    if (key.length > 0) {
        uint8_t ascii;
        uint8_t scan;
        if (!dos_machine_special_key(lower_copy(&session->arena, key), &ascii, &scan)) {
            error_set(error, "tecla desconhecida: %.*s", STR_PRINT(key));
            return false;
        }
        dos_machine_feed_key(&session->machine, ascii, scan);
    }
    if (text.length > 0) {
        dos_machine_feed_text(&session->machine, text);
    }
    return true;
}

void dos_session_key_event(DosSession *session, uint8_t scan, bool down, bool extended) {
    if (session->has_machine) {
        dos_machine_key_event(&session->machine, scan, down, extended);
    }
}

bool dos_session_set_speed(DosSession *session, int percent, Error *error) {
    session->speed = percent;
    return !session->has_machine || dos_machine_set_speed(&session->machine, percent, error);
}

/* ------------------------------------------------------------------ breakpoints */

/* The addresses of a source line. */
static bool line_addresses(DosSession *session, Str file, int line, Vec *addresses,
                           Error *error) {
    if (session->source_map == nullptr) {
        error_set(error, "sem mapa do fonte");
        return false;
    }
    Vec found = dos_srcmap_addresses_for(&session->arena, session->source_map, file, line);
    if (found.count == 0) {
        error_set(error, "nenhuma instrucao em %.*s:%d", STR_PRINT(path_file_name(file)), line);
        return false;
    }
    vec_init(addresses, &session->arena, sizeof(uint32_t));
    for (size_t i = 0; i < found.count; i++) {
        *(uint32_t *)vec_push(addresses) = (uint32_t)*(uint64_t *)vec_at(&found, i);
    }
    return true;
}

/* "file:line": the last colon followed only by digits. */
static bool split_file_line(Str location, Str *file, int *line) {
    size_t colon = location.length;
    while (colon > 0 && location.data[colon - 1] >= '0' && location.data[colon - 1] <= '9') {
        colon -= 1;
    }
    if (colon == location.length || colon == 0 || location.data[colon - 1] != ':') {
        return false;
    }
    int64_t number;
    if (!parse_integer(str_slice(location, colon, location.length), 10, &number)
        || number > 0x7FFFFFFF) {
        return false;
    }
    *file = str_slice(location, 0, colon - 1);
    *line = (int)number;
    return true;
}

bool dos_session_break_insert(DosSession *session, Str location, int *id, Error *error) {
    Arena *arena = &session->arena;
    Vec addresses;
    Str file;
    int line;
    if (split_file_line(location, &file, &line)) {
        if (!is_absolute_path(file) && session->project_root.length > 0) {
            file = format(arena, "%.*s\\%.*s", STR_PRINT(session->project_root),
                          STR_PRINT(file));
        }
        if (!line_addresses(session, file_full_path(arena, file), line, &addresses, error)) {
            return false;
        }
    } else if (str_starts_with(location, STR_LIT("*"))) {
        int64_t address;
        if (!parse_integer(str_slice(location, 1, location.length), 0, &address)
            || address < 0 || address > 0xFFFFF) {
            error_set(error, "endereco invalido: %.*s", STR_PRINT(location));
            return false;
        }
        vec_init(&addresses, arena, sizeof(uint32_t));
        *(uint32_t *)vec_push(&addresses) = (uint32_t)address;
    } else {
        uint32_t address;
        if (!dos_session_symbol_address(session, location, &address)) {
            error_set(error, "simbolo %.*s nao encontrado", STR_PRINT(location));
            return false;
        }
        vec_init(&addresses, arena, sizeof(uint32_t));
        *(uint32_t *)vec_push(&addresses) = address;
    }
    DosSessionBreakpoint *breakpoint = vec_push(&session->breakpoints);
    *breakpoint = (DosSessionBreakpoint){ session->next_breakpoint++, addresses };
    *id = breakpoint->id;
    sync_breakpoints(session);
    return true;
}

void dos_session_break_delete(DosSession *session, Str numbers) {
    size_t at = 0;
    while (at <= numbers.length) {
        size_t end = at;
        while (end < numbers.length && numbers.data[end] != ',') {
            end += 1;
        }
        Str number = str_trim(str_slice(numbers, at, end));
        for (size_t i = 0; i < session->breakpoints.count; i++) {
            DosSessionBreakpoint *breakpoint = vec_at(&session->breakpoints, i);
            char id[16];
            snprintf(id, sizeof id, "%d", breakpoint->id);
            if (str_equal(number, str_from_cstr(id))) {
                DosSessionBreakpoint *items = session->breakpoints.items;
                memmove(items + i, items + i + 1,
                        (session->breakpoints.count - i - 1) * sizeof *items);
                session->breakpoints.count -= 1;
                break;
            }
        }
        at = end + 1;
    }
    sync_breakpoints(session);
}

/* ------------------------------------------------------------------ watchpoints */

static bool is_hex_run(Str text, size_t from, size_t to) {
    if (to <= from || to - from > 4) {
        return false;
    }
    for (size_t i = from; i < to; i++) {
        if (digit_value(text.data[i]) >= 16) {
            return false;
        }
    }
    return true;
}

/* "SSSS:OOOO" in hex, each part 1-4 digits with an optional h. */
static bool parse_seg_off(Str text, uint32_t *linear) {
    size_t colon;
    if (!str_find(text, STR_LIT(":"), &colon)) {
        return false;
    }
    size_t segment_end = colon;
    if (segment_end > 0 && lower_ascii(text.data[segment_end - 1]) == 'h') {
        segment_end -= 1;
    }
    size_t offset_end = text.length;
    if (offset_end > colon + 1 && lower_ascii(text.data[offset_end - 1]) == 'h') {
        offset_end -= 1;
    }
    if (!is_hex_run(text, 0, segment_end) || !is_hex_run(text, colon + 1, offset_end)) {
        return false;
    }
    int64_t segment;
    int64_t offset;
    if (!parse_integer(str_slice(text, 0, segment_end), 16, &segment)
        || !parse_integer(str_slice(text, colon + 1, offset_end), 16, &offset)) {
        return false;
    }
    *linear = (uint32_t)(((segment << 4) + offset) & 0xFFFFF);
    return true;
}

/* A symbol, a number (linear address; "...h" is hex) or SSSS:OOOO. */
static bool parse_location(DosSession *session, Str text, uint32_t *linear, Error *error) {
    Str trimmed = str_trim(text);
    if (parse_seg_off(trimmed, linear) || dos_session_symbol_address(session, trimmed, linear)) {
        return true;
    }
    int64_t value;
    bool parsed = trimmed.length > 0 && lower_ascii(trimmed.data[trimmed.length - 1]) == 'h'
                      ? parse_integer(str_slice(trimmed, 0, trimmed.length - 1), 16, &value)
                      : parse_integer(trimmed, 0, &value);
    if (!parsed || value < 0 || value > 0xFFFFF) {
        error_set(error, "%.*s: use um simbolo, um endereco (0xB8000) ou SSSS:OOOO",
                  STR_PRINT(text));
        return false;
    }
    *linear = (uint32_t)value;
    return true;
}

bool dos_session_watch(DosSession *session, Str expression, Str kind, int *id, Error *error) {
    size_t comma;
    Str location = expression;
    Str size_text = STR_LIT("");
    if (str_find(expression, STR_LIT(","), &comma)) {
        location = str_slice(expression, 0, comma);
        size_text = str_slice(expression, comma + 1, expression.length);
    }
    uint32_t start;
    if (!parse_location(session, location, &start, error)) {
        return false;
    }
    int64_t size = 0;
    if (str_trim(size_text).length > 0) {
        if (!parse_integer(size_text, 0, &size)) {
            error_set(error, "tamanho invalido: %.*s", STR_PRINT(size_text));
            return false;
        }
    } else {
        if (session->symbol_size != nullptr) {
            size = (int64_t)session->symbol_size(session->symbol_context, str_trim(location));
        }
        if (size == 0) {
            size = 2;
        }
    }
    if (size < 1 || size > 0x10000) {
        error_set(error, "o tamanho do watchpoint vai de 1 a 65536 bytes");
        return false;
    }
    if (!str_equal(kind, STR_LIT("write")) && !str_equal(kind, STR_LIT("read"))
        && !str_equal(kind, STR_LIT("access")) && !str_equal(kind, STR_LIT("rw"))) {
        error_set(error, "tipo de watchpoint desconhecido: %.*s", STR_PRINT(kind));
        return false;
    }
    DosSessionWatch *watch = vec_push(&session->watches);
    *watch = (DosSessionWatch){
        .id = session->next_watch++,
        .start = start,
        .size = (uint32_t)size,
        .kind = str_copy(&session->arena, kind),
        .expression = str_copy(&session->arena, str_trim(location)),
    };
    *id = watch->id;
    sync_watches(session);
    return true;
}

void dos_session_watch_delete(DosSession *session, int id) {
    for (size_t i = 0; i < session->watches.count; i++) {
        DosSessionWatch *items = session->watches.items;
        if (items[i].id == id) {
            memmove(items + i, items + i + 1, (session->watches.count - i - 1) * sizeof *items);
            session->watches.count -= 1;
            break;
        }
    }
    sync_watches(session);
}

bool dos_session_int_break(DosSession *session, int number, int ah, int *id, Error *error) {
    if (number < 0 || number > 0xFF || ah < -1 || ah > 0xFF) {
        error_set(error, "INT e AH vao de 00h a FFh");
        return false;
    }
    DosSessionIntBreak *int_break = vec_push(&session->int_breaks);
    *int_break = (DosSessionIntBreak){ session->next_watch++, (uint8_t)number, (int16_t)ah };
    *id = int_break->id;
    sync_watches(session);
    return true;
}

void dos_session_int_break_delete(DosSession *session, int id) {
    for (size_t i = 0; i < session->int_breaks.count; i++) {
        DosSessionIntBreak *items = session->int_breaks.items;
        if (items[i].id == id) {
            memmove(items + i, items + i + 1,
                    (session->int_breaks.count - i - 1) * sizeof *items);
            session->int_breaks.count -= 1;
            break;
        }
    }
    sync_watches(session);
}

/* ------------------------------------------------------------------ going back in time */

static DosStop back_stop(DosSession *session, const char *reason, Str meaning) {
    uint32_t pc = dos_machine_pc(&session->machine);
    DosStop stop = {
        .reason = reason,
        .meaning = meaning,
        .has_address = true,
        .address = pc,
        .function = function_at(session, pc),
        .is_reverse = true,
    };
    if (strcmp(reason, "breakpoint-hit") == 0) {
        stop.breakpoint = breakpoint_at(session, pc);
    }
    session->has_last_fault = false;
    remember(session, &stop);
    return stop;
}

static bool require_history(DosSession *session, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    if (atomic_load(&session->state) == DOS_SESSION_EXITED) {
        error_set(error, "o programa terminou; o historico so vale enquanto ele esta parado");
        return false;
    }
    return true;
}

static bool undo(DosSession *session, Error *error) {
    if (!require_history(session, error)) {
        return false;
    }
    const char *refusal = dos_machine_undo(&session->machine);
    if (refusal != nullptr) {
        error_set(error, "%s", refusal);
        return false;
    }
    return true;
}

bool dos_session_reverse_step_instruction(DosSession *session, DosStop *stop, Error *error) {
    if (!undo(session, error)) {
        return false;
    }
    *stop = back_stop(session, "end-stepping-range", STR_LIT("voltou uma instrucao"));
    return true;
}

static const DosSourceLine *line_at_pc(DosSession *session) {
    return dos_session_asm_line(session, dos_machine_pc(&session->machine));
}

bool dos_session_reverse_step_line(DosSession *session, DosStop *stop, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    DosMachine *machine = &session->machine;
    const DosSourceLine *start = line_at_pc(session);
    if (!undo(session, error)) {
        return false;
    }
    /* Back through the rest of the current line, to the line executed before it. */
    int steps = 1;
    const DosSourceLine *line;
    for (;;) {
        line = line_at_pc(session);
        if (line != nullptr && (start == nullptr || !same_site(line, start))) {
            break;
        }
        if (dos_machine_undo(machine) != nullptr) {
            *stop = back_stop(session, "end-stepping-range",
                              format(&session->arena, "voltou %d instrucoes (fim do historico)",
                                     steps));
            return true;
        }
        steps += 1;
    }
    /* Then to the start of that line. */
    while (dos_machine_history_count(machine) > 0) {
        uint16_t cs;
        uint16_t ip;
        [[maybe_unused]] bool found = dos_machine_history_at(machine, 1, &cs, &ip);
        const DosSourceLine *previous = dos_session_asm_line(
            session, ((uint32_t)(cs << 4) + ip) & 0xFFFFF);
        if (!same_site(previous, line) || dos_machine_undo(machine) != nullptr) {
            break;
        }
        steps += 1;
    }
    *stop = back_stop(session, "end-stepping-range",
                      format(&session->arena, "voltou %d instruc%s", steps,
                             steps == 1 ? "ao" : "oes"));
    return true;
}

bool dos_session_reverse_continue(DosSession *session, DosStop *stop, Error *error) {
    if (!require_history(session, error)) {
        return false;
    }
    DosMachine *machine = &session->machine;
    Arena *arena = &session->arena;
    int steps = 0;
    for (;;) {
        if (dos_machine_history_count(machine) == 0) {
            if (steps == 0) {
                error_set(error, "o historico acabou: nao ha instrucao anterior guardada");
                return false;
            }
            *stop = back_stop(session, "end-stepping-range",
                              format(arena, "voltou %d instrucoes (inicio do historico)", steps));
            return true;
        }
        uint16_t cs;
        uint16_t ip;
        [[maybe_unused]] bool found = dos_machine_history_at(machine, 1, &cs, &ip);
        int watch_id = dos_machine_watch_written_by_last(machine);
        const char *refusal = dos_machine_undo(machine);
        if (refusal != nullptr) {
            if (steps == 0) {
                error_set(error, "%s", refusal);
                return false;
            }
            *stop = back_stop(session, "end-stepping-range",
                              format(arena, "voltou %d instrucoes (antes disso houve efeito no "
                                            "disco, que nao volta)", steps));
            return true;
        }
        steps += 1;
        if (watch_id >= 0) {
            const DosSessionWatch *watch = find_watch(session, watch_id);
            Str expression = watch != nullptr ? watch->expression : STR_LIT("?");
            Str by = where(session, cs, ip);
            *stop = back_stop(session, "watchpoint-trigger",
                              format(arena, "%.*s: a ultima escrita foi aqui (%.*s), antes de "
                                            "executar", STR_PRINT(expression), STR_PRINT(by)));
            stop->has_reverse_watch = true;
            stop->reverse_watch_id = watch_id;
            stop->reverse_watch_expression = expression;
            stop->reverse_watch_by = by;
            remember(session, stop);
            return true;
        }
        if (dos_machine_has_breakpoint(machine, dos_machine_pc(machine))) {
            *stop = back_stop(session, "breakpoint-hit",
                              format(arena, "voltou %d instrucoes ate o breakpoint", steps));
            return true;
        }
    }
}

bool dos_session_history(DosSession *session, Arena *arena, size_t limit, Vec *items,
                         size_t *size, size_t *capacity, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    DosMachine *machine = &session->machine;
    vec_init(items, arena, sizeof(DosHistoryItem));
    size_t count = dos_machine_history_count(machine);
    size_t shown = limit < count ? limit : count;
    for (size_t k = shown; k >= 1; k--) {
        uint16_t cs;
        uint16_t ip;
        if (!dos_machine_history_at(machine, k, &cs, &ip)) {
            continue;
        }
        uint32_t linear = ((uint32_t)(cs << 4) + ip) & 0xFFFFF;
        DosInstruction instruction;
        Str text = STR_LIT("?");
        if (dos_session_instruction_at(session, linear, &instruction, error)) {
            text = str_copy(arena, str_from_cstr(instruction.text));
        }
        const DosSourceLine *line = dos_session_asm_line(session, linear);
        DosHistoryItem *item = vec_push(items);
        *item = (DosHistoryItem){
            .address = linear,
            .seg_off = format(arena, "%04X:%04X", cs, ip),
            .text = text,
            .line = line,
            .source = line != nullptr ? format(arena, "%.*s:%d",
                                               STR_PRINT(path_file_name(line->file)), line->line)
                                      : STR_LIT(""),
        };
    }
    *size = count;
    *capacity = machine->history_enabled ? machine->history.capacity : 0;
    return true;
}

/* ------------------------------------------------------------------ state */

static const char *const REGISTERS16[] = {
    "ax", "bx", "cx", "dx", "si", "di", "bp", "sp", "cs", "ds", "es", "ss", "ip", "flags",
};
static const char *const REGISTERS32[] = {
    "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp",
    "cs", "ds", "es", "ss", "fs", "gs", "ip", "flags",
};

const char *const *dos_session_register_names(const DosSession *session, int *count) {
    if (session->has_machine && session->machine.cpu.used_32bit) {
        *count = (int)(sizeof REGISTERS32 / sizeof *REGISTERS32);
        return REGISTERS32;
    }
    *count = (int)(sizeof REGISTERS16 / sizeof *REGISTERS16);
    return REGISTERS16;
}

typedef struct {
    const char *name;
    bool is_segment;
    uint8_t index;
} RegisterName;

static const RegisterName GENERAL_REGISTERS[] = {
    { "ax", false, DOS_AX }, { "bx", false, DOS_BX }, { "cx", false, DOS_CX },
    { "dx", false, DOS_DX }, { "si", false, DOS_SI }, { "di", false, DOS_DI },
    { "bp", false, DOS_BP }, { "sp", false, DOS_SP }, { "cs", true, DOS_CS },
    { "ds", true, DOS_DS },  { "es", true, DOS_ES },  { "ss", true, DOS_SS },
    { "fs", true, DOS_FS },  { "gs", true, DOS_GS },
};

bool dos_session_register(const DosSession *session, Str name, uint32_t *value) {
    if (!session->has_machine) {
        return false;
    }
    const DosCpu *cpu = &session->machine.cpu;
    if (str_equal(name, STR_LIT("ip"))) {
        *value = cpu->ip;
        return true;
    }
    if (str_equal(name, STR_LIT("flags"))) {
        *value = cpu->flags;
        return true;
    }
    bool extended = name.length == 3 && name.data[0] == 'e';
    Str base = extended ? str_slice(name, 1, 3) : name;
    for (size_t i = 0; i < sizeof GENERAL_REGISTERS / sizeof *GENERAL_REGISTERS; i++) {
        const RegisterName *entry = &GENERAL_REGISTERS[i];
        if (!str_equal(base, str_from_cstr(entry->name)) || (extended && entry->is_segment)) {
            continue;
        }
        if (entry->is_segment) {
            *value = cpu->segments[entry->index];
        } else {
            uint32_t full = cpu->regs[entry->index];
            *value = extended ? full : full & 0xFFFF;
        }
        return true;
    }
    return false;
}

bool dos_session_pc(const DosSession *session, uint32_t *pc, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    *pc = dos_machine_pc(&session->machine);
    return true;
}

bool dos_session_read_memory(const DosSession *session, uint32_t address, void *buffer,
                             size_t size, size_t *copied) {
    if (!session->has_machine) {
        return false;
    }
    *copied = dos_machine_read(&session->machine, address & 0xFFFFF, buffer, size);
    return true;
}

bool dos_session_symbol_address(const DosSession *session, Str name, uint32_t *address) {
    uint64_t value;
    if (session->source_map == nullptr
        || !dos_srcmap_symbol_address(session->source_map, name, &value)) {
        return false;
    }
    *address = (uint32_t)value;
    return true;
}

bool dos_session_instruction_at(const DosSession *session, uint32_t address,
                                DosInstruction *instruction, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    const DosMachine *machine = &session->machine;
    uint32_t cs = machine->cpu.segments[DOS_CS];
    bool in_code = (address >> 4) >= cs && address - (cs << 4) < 0x10000;
    uint32_t segment = in_code ? cs : address >> 4;
    dos_disasm_decode(machine->memory, (uint16_t)segment, (uint16_t)(address - (segment << 4)),
                      instruction);
    return true;
}

bool dos_session_disassemble(const DosSession *session, Arena *arena, uint32_t start,
                             uint32_t end, Vec *lines, Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    uint32_t pc = dos_machine_pc(&session->machine);
    uint64_t address = start;
    uint64_t known;
    if (session->source_map != nullptr
        && dos_srcmap_first_address_in(session->source_map, start, pc, &known)) {
        address = known;
    }
    vec_init(lines, arena, sizeof(DosDisassemblyLine));
    while (address < end && lines->count < 256) {
        DosInstruction instruction;
        if (!dos_session_instruction_at(session, (uint32_t)address, &instruction, error)) {
            return false;
        }
        if (address < pc && pc < address + instruction.length) {
            address = pc;                       /* out of step with the code: restart at PC */
            continue;
        }
        *(DosDisassemblyLine *)vec_push(lines) = (DosDisassemblyLine){
            (uint32_t)address, str_copy(arena, str_from_cstr(instruction.text)) };
        address += instruction.length;
    }
    return true;
}

typedef struct {
    const char *name;
    uint8_t index;              /* 0..7: AL, CL, DL, BL, AH, CH, DH, BH */
} HalfRegister;

static const HalfRegister HALF_REGISTERS[] = {
    { "al", 0 }, { "ah", 4 }, { "bl", 3 }, { "bh", 7 },
    { "cl", 1 }, { "ch", 5 }, { "dl", 2 }, { "dh", 6 },
};

bool dos_session_evaluate(const DosSession *session, Arena *arena, Str expression, Str *value,
                          Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    Str trimmed = str_trim(expression);
    Str name = lower_copy(arena, trimmed);
    while (str_starts_with(name, STR_LIT("$"))) {
        name = str_slice(name, 1, name.length);
    }
    uint32_t number;
    if (dos_session_register(session, name, &number)) {
        *value = format(arena, "0x%04x", number);
        return true;
    }
    for (size_t i = 0; i < sizeof HALF_REGISTERS / sizeof *HALF_REGISTERS; i++) {
        if (str_equal(name, str_from_cstr(HALF_REGISTERS[i].name))) {
            *value = format(arena, "0x%02x",
                            dos_cpu_reg8(&session->machine.cpu, HALF_REGISTERS[i].index));
            return true;
        }
    }
    if (str_equal(name, STR_LIT("pc"))) {
        *value = format(arena, "0x%x", dos_machine_pc(&session->machine));
        return true;
    }
    if (dos_session_symbol_address(session, trimmed, &number)) {
        *value = format(arena, "0x%x", number);
        return true;
    }
    int64_t integer;
    if (parse_integer(name, 0, &integer)) {
        *value = format(arena, "%lld", (long long)integer);
        return true;
    }
    error_set(error, "expressao nao suportada na depuracao de DOS: %.*s", STR_PRINT(expression));
    return false;
}

/* ------------------------------------------------------------------ the stack */

/* A word at segment:offset, the offset wrapping within the segment; no watch sees it. */
static uint16_t stack_word(const DosMachine *machine, uint32_t segment, uint32_t offset) {
    uint32_t base = segment << 4;
    uint8_t low = machine->memory[(base + (offset & 0xFFFF)) & 0xFFFFF];
    uint8_t high = machine->memory[(base + ((offset + 1) & 0xFFFF)) & 0xFFFFF];
    return (uint16_t)(low | high << 8);
}

static uint32_t stack_top(const DosMachine *machine, uint32_t ss) {
    if (ss == machine->stack_top_segment && machine->stack_top_offset != 0) {
        return machine->stack_top_offset;
    }
    return 0x10000;
}

/* A return address: the line before it is a CALL, and is not the line at it. */
static const DosSourceLine *call_before(const DosSession *session, uint64_t return_address) {
    const DosSourceLine *line = dos_session_asm_line(session, return_address - 1);
    if (line == nullptr || line->text.length < 4) {
        return nullptr;
    }
    Str start = str_slice(line->text, 0, 4);
    bool is_call = lower_ascii(start.data[0]) == 'c' && lower_ascii(start.data[1]) == 'a'
                   && lower_ascii(start.data[2]) == 'l' && lower_ascii(start.data[3]) == 'l';
    if (!is_call || line == dos_session_asm_line(session, return_address)) {
        return nullptr;
    }
    return line;
}

static DosFrame make_frame(const DosSession *session, int level, uint64_t address,
                           const DosSourceLine *line) {
    return (DosFrame){ level, (uint32_t)address,
                       function_at(session, level == 0 ? address : address - 1), line };
}

bool dos_session_backtrace(const DosSession *session, Arena *arena, int limit, Vec *frames,
                           Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    const DosMachine *machine = &session->machine;
    const DosCpu *cpu = &machine->cpu;
    uint32_t pc = dos_machine_pc(machine);
    vec_init(frames, arena, sizeof(DosFrame));
    *(DosFrame *)vec_push(frames) = make_frame(session, 0, pc, dos_session_asm_line(session, pc));
    uint32_t ss = cpu->segments[DOS_SS];
    uint32_t offset = dos_cpu_reg16(cpu, DOS_SP);
    uint64_t code_base = (uint64_t)cpu->segments[DOS_CS] << 4;
    uint32_t top = stack_top(machine, ss);
    while (offset + 2 <= top && offset <= 0xFFFC && (int)frames->count < limit) {
        uint16_t word = stack_word(machine, ss, offset);
        offset += 2;
        /* call near pushes IP; call far (an .EXE with several code segments) IP and CS. */
        uint64_t near = code_base + word;
        uint64_t far = (((uint64_t)stack_word(machine, ss, offset) << 4) + word) & 0xFFFFF;
        uint64_t candidates[2] = { near, far };
        for (int i = 0; i < 2; i++) {
            const DosSourceLine *call = call_before(session, candidates[i]);
            if (call == nullptr) {
                continue;
            }
            DosFrame frame = make_frame(session, (int)frames->count, candidates[i], call);
            *(DosFrame *)vec_push(frames) = frame;
            if (candidates[i] != near) {
                offset += 2;
            }
            break;
        }
    }
    if (offset >= 0xFFFE && ss == DOS_PSP_SEGMENT && (int)frames->count < limit
        && stack_word(machine, ss, 0xFFFE) == 0) {
        DosFrame dos = { (int)frames->count, (uint32_t)DOS_PSP_SEGMENT << 4,
                         STR_LIT("DOS (RET volta ao PSP:0000 = INT 20h)"), nullptr };
        *(DosFrame *)vec_push(frames) = dos;
    }
    return true;
}

bool dos_session_stack_words(const DosSession *session, Arena *arena, int count, Vec *words,
                             Error *error) {
    if (!require_machine(session, error)) {
        return false;
    }
    const DosMachine *machine = &session->machine;
    const DosCpu *cpu = &machine->cpu;
    uint32_t ss = cpu->segments[DOS_SS];
    uint32_t sp = dos_cpu_reg16(cpu, DOS_SP);
    uint64_t code_base = (uint64_t)cpu->segments[DOS_CS] << 4;
    uint32_t top = stack_top(machine, ss);
    vec_init(words, arena, sizeof(DosStackWord));
    for (int k = 0; k < count; k++) {
        uint32_t offset = sp + 2 * (uint32_t)k;
        if (offset > 0xFFFE || offset >= top) {
            break;
        }
        uint16_t value = stack_word(machine, ss, offset);
        Str note = STR_LIT("");
        const DosSourceLine *call = call_before(session, code_base + value);
        if (call != nullptr) {
            note = format(arena, "retorno para %.*s:%d (%.*s)",
                          STR_PRINT(path_file_name(call->file)), call->line,
                          STR_PRINT(call->text));
        } else if (ss == DOS_PSP_SEGMENT && offset == 0xFFFE && value == 0) {
            note = STR_LIT("retorno ao DOS (PSP:0000, INT 20h)");
        }
        *(DosStackWord *)vec_push(words) = (DosStackWord){
            (ss << 4) + offset, format(arena, "%04X:%04X", ss, offset), value, note };
    }
    return true;
}

/* ------------------------------------------------------------------ explaining a stop */

static const char *fault_hint(const char *kind) {
    static const struct {
        const char *kind;
        const char *hint;
    } hints[] = {
        { "divide", "Antes de DIV/IDIV confira o divisor (zero?) e a parte alta do dividendo: DX "
                    "(16 bits) ou AH (8 bits) precisa estar zerada (ou com o sinal estendido por "
                    "CWD/CBW no IDIV); se o quociente nao cabe em AX/AL o 8086 tambem gera o "
                    "INT 0." },
        { "invalid", "O processador encontrou bytes que nao formam instrucao: costuma ser um "
                     "salto/call/ret para um lugar errado (pilha desequilibrada antes do RET, "
                     "dados no meio do codigo sem um jmp por cima, ou o programa caiu no fim do "
                     "codigo sem terminar com INT 21h/4Ch)." },
        { "unsupported", "O emulador do asmdbg cobre o 8086/80186. Para instrucoes de 386+ use "
                         "as equivalentes de 16 bits." },
        { "dos", "A funcao do DOS usada nao e implementada pelo emulador do asmdbg." },
        { "bound", "BOUND achou o indice fora dos limites declarados." },
        { "overflow", "INTO executado com OF=1." },
    };
    for (size_t i = 0; i < sizeof hints / sizeof *hints; i++) {
        if (strcmp(hints[i].kind, kind) == 0) {
            return hints[i].hint;
        }
    }
    return nullptr;
}

bool dos_session_explain(const DosSession *session, Arena *arena, DosExplanation *explanation,
                         Error *error) {
    if (!session->has_last_stop) {
        error_set(error, "nada para explicar");
        return false;
    }
    if (!require_machine(session, error)) {
        return false;
    }
    const DosMachine *machine = &session->machine;
    const DosStop *stop = &session->last_stop;
    uint32_t pc = dos_machine_pc(machine);
    uint16_t cs = machine->cpu.segments[DOS_CS];
    uint16_t ip = machine->cpu.ip;
    const DosSourceLine *line = dos_session_asm_line(session, pc);
    Str place = line != nullptr ? format(arena, "%.*s:%d", STR_PRINT(path_file_name(line->file)),
                                         line->line)
                                : format(arena, "%04X:%04X", cs, ip);
    DosInstruction instruction;
    Str text_of_instruction = STR_LIT("None");
    if (dos_session_instruction_at(session, pc, &instruction, error)) {
        text_of_instruction = str_copy(arena, str_from_cstr(instruction.text));
    }
    StrBuilder text;
    str_builder_init(&text, arena);
    if (session->has_last_fault) {
        const DosRunStop *fault = &session->last_fault;
        str_builder_append_format(&text, "O programa parou em %.*s (%04X:%04X): %.*s",
                                  STR_PRINT(place), cs, ip, STR_PRINT(text_of_instruction));
        if (fault->message[0] != '\0') {
            str_builder_append_format(&text, "\n%s", fault->message);
        }
        const char *hint = fault_hint(fault->fault_kind);
        if (hint != nullptr) {
            str_builder_append_format(&text, "\n%s", hint);
        }
        explanation->cause = str_copy(arena, str_from_cstr(fault->fault_kind));
    } else {
        str_builder_append_format(&text, "Parado em %.*s: %.*s (%s%s%s)", STR_PRINT(place),
                                  STR_PRINT(text_of_instruction), stop->reason,
                                  stop->signal != nullptr ? " " : "",
                                  stop->signal != nullptr ? stop->signal : "");
        explanation->cause = str_copy(arena, str_from_cstr(stop->reason));
    }
    explanation->text = str_builder_result(&text);
    explanation->address = pc;
    explanation->instruction = text_of_instruction;
    return true;
}
