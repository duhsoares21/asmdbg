/*
 * dos/machine.c — the machine: memory layout, loading, the run loop, interrupts and IRQs,
 * the keyboard queues, the virtual clock, and the history and watchpoints of the debugger.
 *
 * The BIOS and DOS functions themselves are in dos/bios.c and dos/kernel.c; this file
 * decides when they run (native_interrupt) and gives them the services declared at the end
 * of machine.h.
 */
#include "dos/machine.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "base/clock.h"
#include "dos/alu.h"
#include "dos/bios.h"
#include "dos/cp437.h"
#include "dos/font.h"
#include "dos/kernel.h"
#include "dos/mz.h"

enum { AL = 0, AH = 4 };

/* ------------------------------------------------------------------ history records */
/*
 * What one instruction changed besides the registers, journaled in its history entry.
 * The state outside memory is saved as a group (written in this order, so that undo, which
 * plays records newest first, meets RECORD_SOFT first and the variable parts after it):
 * RECORD_LINE, RECORD_STDIN, RECORD_BLOCKS, RECORD_FILE_POSITIONS, RECORD_SOFT.
 */
enum : uint8_t {
    RECORD_BYTE,            /* linear address (4 bytes), old value (1) */
    RECORD_BLOCK,           /* linear address (4 bytes), old bytes */
    RECORD_KEY,             /* a DosKey taken from the BIOS buffer */
    RECORD_HW_KEY,          /* a byte taken from the hardware key queue */
    RECORD_SOFT,            /* SoftState */
    RECORD_LINE,            /* the line being typed */
    RECORD_STDIN,           /* typed bytes not yet read through handle 0 */
    RECORD_BLOCKS,          /* the DOS memory blocks */
    RECORD_FILE_POSITIONS,  /* FilePosition of each open file */
    RECORD_PALETTE,         /* DosPalette */
    RECORD_BARRIER,         /* text: what the instruction did that cannot be undone */
};

typedef struct {
    DosDevices devices;
    int16_t pending_scan;
    int16_t chain;
    bool line_active;
    uint16_t dta_segment;
    uint16_t dta_offset;
    size_t output_length;
} SoftState;

typedef struct {
    uint64_t position;
    uint8_t handle;
} FilePosition;

static void record(DosMachine *machine, uint8_t kind, const void *payload, size_t size) {
    dos_history_record(&machine->history, kind, payload, size, nullptr, 0);
}

static bool owner_of(const DosMachine *machine, uint32_t linear, const DosWatch **owner);

/* An access to a watched byte: the first one that matches its kind stops the run after the
   instruction. */
static void watch_access(DosMachine *machine, uint32_t linear, bool is_read) {
    const DosWatch *watch;
    if (!owner_of(machine, linear, &watch) || machine->has_watch_hit) {
        return;
    }
    if (!(watch->kind & (is_read ? DOS_WATCH_READ : DOS_WATCH_WRITE))) {
        return;
    }
    machine->has_watch_hit = true;
    DosWatchHit *hit = &machine->watch_hit;
    hit->id = watch->id;
    hit->address = linear;
    hit->is_read = is_read;
    hit->size = watch->size;
    uint32_t kept = watch->size < DOS_WATCH_OLD_CAPACITY ? watch->size : DOS_WATCH_OLD_CAPACITY;
    for (uint32_t i = 0; i < kept; i++) {
        hit->old[i] = machine->memory[(watch->start + i) & (DOS_MEMORY_SIZE - 1)];
    }
}

static bool is_watched(const DosMachine *machine, uint32_t linear) {
    return machine->watch_count > 0 && (machine->watched_bits[linear >> 3] >> (linear & 7)) & 1;
}

static bool is_recording_flow(const DosMachine *machine) {
    return machine->flow != nullptr && machine->flow->is_recording;
}

/* Called before every byte written, by the CPU (through the bus, `by_program`) and by the
   handlers. */
static void before_write(DosMachine *machine, uint32_t linear, bool by_program) {
    if (is_recording_flow(machine)) {
        dos_flow_note_write(machine->flow, linear, 1, by_program);
    }
    if (machine->journaling) {
        uint8_t payload[5];
        memcpy(payload, &linear, 4);
        payload[4] = machine->memory[linear];
        record(machine, RECORD_BYTE, payload, sizeof payload);
    }
    if (is_watched(machine, linear)) {
        watch_access(machine, linear, false);
    }
}

void dos_machine_poke(DosMachine *machine, uint32_t linear, uint8_t value) {
    before_write(machine, linear, false);
    machine->memory[linear] = value;
}

/* Before `size` bytes at `linear` are replaced: one record for the whole block, and one
   watchpoint check (the first watch it overlaps). */
static void before_block_write(DosMachine *machine, uint32_t linear, size_t size) {
    if (is_recording_flow(machine)) {
        dos_flow_note_write(machine->flow, linear, size, false);
    }
    if (machine->journaling) {
        dos_history_record(&machine->history, RECORD_BLOCK, &linear, 4,
                           machine->memory + linear, size);
    }
    for (int i = 0; i < machine->watch_count; i++) {
        const DosWatch *watch = &machine->watches[i];
        if (watch->start < linear + size && linear < watch->start + watch->size) {
            watch_access(machine, watch->start > linear ? watch->start : linear, false);
            break;
        }
    }
}

void dos_machine_poke_block(DosMachine *machine, uint32_t linear, const uint8_t *data,
                            size_t size) {
    before_block_write(machine, linear, size);
    memcpy(machine->memory + linear, data, size);
}

void dos_machine_fill(DosMachine *machine, uint32_t linear, uint8_t value, size_t size) {
    before_block_write(machine, linear, size);
    memset(machine->memory + linear, value, size);
}

void dos_machine_note_soft_state(DosMachine *machine) {
    if (!machine->journaling || machine->soft_state_noted) {
        return;
    }
    machine->soft_state_noted = true;
    if (machine->line_active) {
        record(machine, RECORD_LINE, machine->line, machine->line_length);
    }
    if (machine->stdin_length > 0) {
        record(machine, RECORD_STDIN, machine->stdin_buffer, machine->stdin_length);
    }
    record(machine, RECORD_BLOCKS, machine->blocks,
           (size_t)machine->block_count * sizeof machine->blocks[0]);

    FilePosition positions[DOS_MAX_FILES];
    int open_count = 0;
    for (int handle = 0; handle < DOS_MAX_FILES; handle++) {
        uint64_t position;
        if (dos_kernel_file_position(machine, handle, &position)) {
            positions[open_count++] = (FilePosition){ position, (uint8_t)handle };
        }
    }
    if (open_count > 0) {
        record(machine, RECORD_FILE_POSITIONS, positions, (size_t)open_count * sizeof positions[0]);
    }

    SoftState state;
    memset(&state, 0, sizeof state);
    state.devices = machine->devices;
    state.pending_scan = machine->pending_scan;
    state.chain = machine->chain;
    state.line_active = machine->line_active;
    state.dta_segment = machine->dta_segment;
    state.dta_offset = machine->dta_offset;
    state.output_length = machine->output.length;
    record(machine, RECORD_SOFT, &state, sizeof state);
}

void dos_machine_note_palette(DosMachine *machine) {
    if (is_recording_flow(machine)) {
        dos_flow_note_palette(machine->flow, false);
    }
    if (!machine->journaling || machine->palette_noted) {
        return;
    }
    machine->palette_noted = true;
    record(machine, RECORD_PALETTE, &machine->palette, sizeof machine->palette);
}

void dos_machine_note_barrier(DosMachine *machine, const char *what) {
    if (machine->journaling) {
        record(machine, RECORD_BARRIER, what, strlen(what));
    }
}

static void speaker_update(DosMachine *machine);
static void push_key_front(DosMachine *machine, DosKey key);
static void push_hw_key_front(DosMachine *machine, uint8_t byte);

static void restore_soft_state(DosMachine *machine, const SoftState *state) {
    machine->devices = state->devices;
    speaker_update(machine);
    machine->pending_scan = state->pending_scan;
    machine->chain = state->chain;
    machine->line_active = state->line_active;
    machine->dta_segment = state->dta_segment;
    machine->dta_offset = state->dta_offset;
    if (state->output_length < machine->output.length) {
        machine->output.length = state->output_length;
    }
    /* The variable parts come next in the walk; absent ones were empty. */
    machine->line_length = 0;
    machine->stdin_length = 0;
    machine->block_count = 0;
}

/* Undoes one record. A block's old bytes go straight from the journal into memory; every
   other payload is small. */
static void undo_record(DosMachine *machine, const DosHistoryRecord *walk) {
    const DosHistory *history = &machine->history;
    uint8_t payload[DOS_MAX_FILES * sizeof(FilePosition)];
    uint32_t linear;
    if (walk->kind == RECORD_BLOCK) {
        dos_history_read(history, walk->payload, &linear, 4);
        dos_history_read(history, walk->payload + 4, machine->memory + linear, walk->size - 4);
        return;
    }
    size_t size = walk->size;
    dos_history_read(history, walk->payload, payload, size);
    switch (walk->kind) {
    case RECORD_BYTE:
        memcpy(&linear, payload, 4);
        machine->memory[linear] = payload[4];
        break;
    case RECORD_KEY: {
        DosKey key;
        memcpy(&key, payload, sizeof key);
        push_key_front(machine, key);
        break;
    }
    case RECORD_HW_KEY:
        push_hw_key_front(machine, payload[0]);
        break;
    case RECORD_SOFT: {
        SoftState state;
        memcpy(&state, payload, sizeof state);
        restore_soft_state(machine, &state);
        break;
    }
    case RECORD_LINE:
        memcpy(machine->line, payload, size);
        machine->line_length = (uint8_t)size;
        break;
    case RECORD_STDIN:
        memcpy(machine->stdin_buffer, payload, size);
        machine->stdin_length = (uint8_t)size;
        break;
    case RECORD_BLOCKS:
        memcpy(machine->blocks, payload, size);
        machine->block_count = (int)(size / sizeof machine->blocks[0]);
        break;
    case RECORD_FILE_POSITIONS:
        for (size_t at = 0; at < size; at += sizeof(FilePosition)) {
            FilePosition file;
            memcpy(&file, payload + at, sizeof file);
            dos_kernel_set_file_position(machine, file.handle, file.position);
        }
        break;
    case RECORD_PALETTE:
        memcpy(&machine->palette, payload, sizeof machine->palette);
        break;
    default:                        /* RECORD_BARRIER only blocks undo */
        break;
    }
}

/* Undoes the newest history entry and removes it. */
static void undo_newest(DosMachine *machine) {
    const DosHistoryEntry *entry = dos_history_entry(&machine->history, 1);
    DosHistoryRecord walk;
    bool more = dos_history_last_record(&machine->history, entry, &walk);
    while (more) {
        undo_record(machine, &walk);
        more = dos_history_previous_record(&machine->history, entry, &walk);
    }

    DosCpu *cpu = &machine->cpu;
    memcpy(cpu->regs, entry->cpu.regs, sizeof cpu->regs);
    memcpy(cpu->segments, entry->cpu.segments, sizeof cpu->segments);
    cpu->ip = entry->cpu.ip;
    cpu->flags = entry->cpu.flags;
    cpu->instruction_count = entry->cpu.instruction_count;
    machine->exited = false;
    machine->has_watch_hit = false;
    dos_history_pop(&machine->history);
}

/* The instruction did not finish (a key is missing, a fault puts CS:IP back on it): its
   entry leaves the history, and what it had done is undone. */
static void drop_partial_instruction(DosMachine *machine) {
    bool entry_is_current = machine->history_enabled && machine->journaling
                            && !machine->history.current_lost && machine->history.count > 0;
    if (entry_is_current) {
        undo_newest(machine);
    }
    machine->journaling = false;
    if (is_recording_flow(machine)) {
        dos_flow_cancel_instruction(machine->flow);
    }
}

/* ------------------------------------------------------------------ halts */

void dos_machine_halt_exit(DosMachine *machine, int code, const char *note) {
    machine->halt = (DosHalt){ .kind = DOS_HALT_EXIT, .exit_code = code };
    snprintf(machine->halt.message, sizeof machine->halt.message, "%s", note);
}

void dos_machine_halt_trap(DosMachine *machine) {
    machine->halt = (DosHalt){ .kind = DOS_HALT_TRAP };
}

void dos_machine_halt_fault(DosMachine *machine, const char *kind, bool rewind,
                            const char *format, ...) {
    machine->halt = (DosHalt){ .kind = DOS_HALT_FAULT, .rewind = rewind, .fault_kind = kind };
    va_list args;
    va_start(args, format);
    vsnprintf(machine->halt.message, sizeof machine->halt.message, format, args);
    va_end(args);
}

static void halt_need_input(DosMachine *machine, bool interrupted) {
    machine->halt = (DosHalt){ .kind = DOS_HALT_NEED_INPUT, .interrupted = interrupted };
}

/* ------------------------------------------------------------------ BIOS data area */

uint8_t dos_machine_bda(const DosMachine *machine, uint16_t offset) {
    return machine->memory[DOS_BDA + offset];
}

void dos_machine_set_bda(DosMachine *machine, uint16_t offset, uint8_t value) {
    dos_machine_poke(machine, DOS_BDA + offset, value);
}

void dos_machine_set_bda16(DosMachine *machine, uint16_t offset, uint16_t value) {
    dos_machine_poke(machine, DOS_BDA + offset, (uint8_t)value);
    dos_machine_poke(machine, DOS_BDA + offset + 1, (uint8_t)(value >> 8));
}

uint8_t dos_machine_video_mode(const DosMachine *machine) {
    return dos_machine_bda(machine, 0x49);
}

int dos_machine_columns(const DosMachine *machine) {
    return dos_machine_bda(machine, 0x4A);
}

int dos_machine_rows(const DosMachine *machine) {
    return dos_machine_bda(machine, 0x84) + 1;
}

void dos_machine_cursor(const DosMachine *machine, int *row, int *column) {
    *row = dos_machine_bda(machine, 0x51);
    *column = dos_machine_bda(machine, 0x50);
}

/* ------------------------------------------------------------------ output */

void dos_machine_emit(DosMachine *machine, uint8_t c) {
    str_builder_append_char(&machine->output, (char)c);
    if (machine->events.output != nullptr) {
        char utf8[3];
        int length = dos_cp437_to_utf8(c, utf8);
        machine->events.output(machine->events.context, (Str){ utf8, (size_t)length });
    }
}

Str dos_machine_output_text(const DosMachine *machine, Arena *arena) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < machine->output.length; i++) {
        dos_cp437_append_utf8(&text, (uint8_t)machine->output.data[i]);
    }
    return str_builder_result(&text);
}

Str dos_machine_screen_line(const DosMachine *machine, Arena *arena, int row) {
    if (!dos_bios_is_text_mode(machine)) {
        return (Str){ "", 0 };
    }
    int columns = dos_machine_columns(machine);
    uint32_t cell = ((uint32_t)DOS_TEXT_SEGMENT << 4) + (uint32_t)(row * columns) * 2;
    int length = columns;
    while (length > 0 && dos_cp437_is_space(machine->memory[cell + (uint32_t)(length - 1) * 2])) {
        length -= 1;
    }
    StrBuilder text;
    str_builder_init(&text, arena);
    for (int column = 0; column < length; column++) {
        dos_cp437_append_utf8(&text, machine->memory[cell + (uint32_t)column * 2]);
    }
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ keyboard */

/* The scan code of a character on a US keyboard, as INT 16h reports it; 0 if unknown. */
static uint8_t scan_code_for(uint8_t c) {
    static const char *const rows[] = { "1234567890-=", "qwertyuiop[]", "asdfghjkl;'`",
                                        "zxcvbnm,./" };
    static const uint8_t row_starts[] = { 0x02, 0x10, 0x1E, 0x2C };
    static const char shifted_digits[] = "!@#$%^&*()_+";
    switch (c) {
    case 0x1B: return 0x01;
    case 0x08: return 0x0E;
    case 0x09: return 0x0F;
    case 0x0D: return 0x1C;
    case 0x20: return 0x39;
    default: break;
    }
    if (c == 0) {
        return 0;
    }
    const char *shifted = strchr(shifted_digits, c);
    if (shifted != nullptr) {
        c = (uint8_t)rows[0][shifted - shifted_digits];
    }
    if (c >= 'A' && c <= 'Z') {
        c = (uint8_t)(c - 'A' + 'a');
    }
    for (int row = 0; row < 4; row++) {
        const char *found = strchr(rows[row], c);
        if (found != nullptr) {
            return (uint8_t)(row_starts[row] + (found - rows[row]));
        }
    }
    return 0;
}

void dos_machine_feed_key(DosMachine *machine, uint8_t ascii, int scan) {
    uint8_t scan_code = scan >= 0 ? (uint8_t)scan : scan_code_for(ascii);
    mutex_lock(&machine->lock);
    if (machine->key_count < DOS_KEY_QUEUE_CAPACITY) {
        int last = (machine->key_first + machine->key_count) % DOS_KEY_QUEUE_CAPACITY;
        machine->keys[last] = (DosKey){ ascii, scan_code };
        machine->key_count += 1;
    }
    /* Port 60h shows the key at once, as on the PC (a byte write: a stale read is harmless). */
    machine->devices.last_scan = scan_code;
    condition_wake_all(&machine->key_arrived);
    mutex_unlock(&machine->lock);
}

static void push_hw_key(DosMachine *machine, uint8_t byte) {
    if (machine->hw_key_count < DOS_HW_KEY_QUEUE_CAPACITY) {
        int last = (machine->hw_key_first + machine->hw_key_count) % DOS_HW_KEY_QUEUE_CAPACITY;
        machine->hw_keys[last] = byte;
        machine->hw_key_count += 1;
    }
}

void dos_machine_key_event(DosMachine *machine, uint8_t scan, bool down, bool extended) {
    mutex_lock(&machine->lock);
    if (extended) {
        push_hw_key(machine, 0xE0);
    }
    push_hw_key(machine, (uint8_t)((scan & 0x7F) | (down ? 0 : 0x80)));
    mutex_unlock(&machine->lock);
}

void dos_machine_feed_text(DosMachine *machine, Str text) {
    Arena scratch;
    arena_init(&scratch, 4096);
    Str bytes = dos_cp437_from_utf8(&scratch, text);
    for (size_t i = 0; i < bytes.length; i++) {
        uint8_t c = (uint8_t)bytes.data[i];
        dos_machine_feed_key(machine, c == '\n' ? 0x0D : c, -1);
    }
    arena_free(&scratch);
}

/* Undo puts a taken key back where it was, at the front. */
static void push_key_front(DosMachine *machine, DosKey key) {
    mutex_lock(&machine->lock);
    if (machine->key_count < DOS_KEY_QUEUE_CAPACITY) {
        machine->key_first = (machine->key_first + DOS_KEY_QUEUE_CAPACITY - 1)
                             % DOS_KEY_QUEUE_CAPACITY;
        machine->keys[machine->key_first] = key;
        machine->key_count += 1;
    }
    mutex_unlock(&machine->lock);
}

static void push_hw_key_front(DosMachine *machine, uint8_t byte) {
    mutex_lock(&machine->lock);
    if (machine->hw_key_count < DOS_HW_KEY_QUEUE_CAPACITY) {
        machine->hw_key_first = (machine->hw_key_first + DOS_HW_KEY_QUEUE_CAPACITY - 1)
                                % DOS_HW_KEY_QUEUE_CAPACITY;
        machine->hw_keys[machine->hw_key_first] = byte;
        machine->hw_key_count += 1;
    }
    mutex_unlock(&machine->lock);
}

static void report_waiting(DosMachine *machine, bool waiting) {
    atomic_store(&machine->waiting_input, waiting);
    if (machine->events.waiting_input != nullptr) {
        machine->events.waiting_input(machine->events.context, waiting);
    }
}

bool dos_machine_take_key(DosMachine *machine, bool remove, DosKey *key) {
    mutex_lock(&machine->lock);
    while (machine->key_count == 0) {
        if (!machine->blocking_input || atomic_load(&machine->stop_requested)) {
            mutex_unlock(&machine->lock);
            halt_need_input(machine, machine->blocking_input);
            return false;
        }
        if (!atomic_load(&machine->waiting_input)) {
            /* The event handler runs without the lock: it may well touch the machine. */
            mutex_unlock(&machine->lock);
            report_waiting(machine, true);
            mutex_lock(&machine->lock);
            continue;
        }
        condition_wait(&machine->key_arrived, &machine->lock, 0.05);
    }
    *key = machine->keys[machine->key_first];
    if (remove) {
        machine->key_first = (machine->key_first + 1) % DOS_KEY_QUEUE_CAPACITY;
        machine->key_count -= 1;
    }
    mutex_unlock(&machine->lock);

    if (atomic_load(&machine->waiting_input)) {
        report_waiting(machine, false);
    }
    if (remove && machine->journaling) {
        record(machine, RECORD_KEY, key, sizeof *key);   /* undo gives the key back */
    }
    return true;
}

bool dos_machine_peek_key(DosMachine *machine, DosKey *key) {
    mutex_lock(&machine->lock);
    bool available = machine->key_count > 0;
    if (available) {
        *key = machine->keys[machine->key_first];
    }
    mutex_unlock(&machine->lock);
    return available;
}

bool dos_machine_has_key(DosMachine *machine) {
    DosKey ignored;
    return dos_machine_peek_key(machine, &ignored);
}

void dos_machine_flush_keys(DosMachine *machine) {
    mutex_lock(&machine->lock);
    machine->key_count = 0;
    mutex_unlock(&machine->lock);
}

bool dos_machine_special_key(Str name, uint8_t *ascii, uint8_t *scan) {
    static const struct {
        const char *name;
        uint8_t ascii;
        uint8_t scan;
    } keys[] = {
        { "up", 0, 0x48 },     { "down", 0, 0x50 },   { "left", 0, 0x4B },
        { "right", 0, 0x4D },  { "home", 0, 0x47 },   { "end", 0, 0x4F },
        { "pgup", 0, 0x49 },   { "pgdn", 0, 0x51 },   { "ins", 0, 0x52 },
        { "del", 0, 0x53 },    { "f1", 0, 0x3B },     { "f2", 0, 0x3C },
        { "f3", 0, 0x3D },     { "f4", 0, 0x3E },     { "f5", 0, 0x3F },
        { "f6", 0, 0x40 },     { "f7", 0, 0x41 },     { "f8", 0, 0x42 },
        { "f9", 0, 0x43 },     { "f10", 0, 0x44 },    { "esc", 0x1B, 0x01 },
        { "enter", 0x0D, 0x1C }, { "backspace", 0x08, 0x0E }, { "tab", 0x09, 0x0F },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (str_equal(name, str_from_cstr(keys[i].name))) {
            *ascii = keys[i].ascii;
            *scan = keys[i].scan;
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ clock and speed */

static double speed_scale(const DosMachine *machine) {
    return machine->speed == 0 ? 1.0 : machine->speed / 100.0;
}

double dos_machine_virtual_time(const DosMachine *machine) {
    if (machine->wall_start < 0) {
        return machine->clock_base;
    }
    return machine->clock_base + (clock_seconds() - machine->wall_start) * speed_scale(machine);
}

bool dos_machine_set_speed(DosMachine *machine, int percent, Error *error) {
    if (percent != 0 && (percent < 1 || percent > 1000)) {
        error_set(error, "velocidade entre 1%% e 1000%% (ou maxima)");
        return false;
    }
    double now = clock_seconds();
    if (machine->wall_start >= 0) {
        machine->clock_base = dos_machine_virtual_time(machine);
        machine->wall_start = now;
    }
    machine->speed = percent;
    machine->ips_wall = now;
    machine->ips_count = machine->cpu.instruction_count;
    return true;
}

/* Below 100% speed, sleeps when the program runs ahead of the reference CPU. */
static void throttle(DosMachine *machine) {
    double target = DOS_REFERENCE_IPS * speed_scale(machine);
    double now = clock_seconds();
    double ahead = (double)(machine->cpu.instruction_count - machine->ips_count) / target
                   - (now - machine->ips_wall);
    if (ahead > 0.002) {
        clock_sleep(ahead < 0.05 ? ahead : 0.05);
    } else if (ahead < -0.25) {
        /* Fell behind (waiting for a key, a slow host): catch up without a burst. */
        machine->ips_wall = now;
        machine->ips_count = machine->cpu.instruction_count;
    }
}

void dos_machine_wait(DosMachine *machine, uint64_t microseconds) {
    double end = clock_seconds() + (double)microseconds / 1e6 / speed_scale(machine);
    while (!atomic_load(&machine->stop_requested)) {
        double left = end - clock_seconds();
        if (left <= 0) {
            break;
        }
        clock_sleep(left < 0.02 ? left : 0.02);
    }
}

/* ------------------------------------------------------------------ ports */

static void speaker_update(DosMachine *machine) {
    int frequency = dos_devices_speaker_frequency(&machine->devices);
    if (frequency != machine->speaker_frequency) {
        machine->speaker_frequency = frequency;
        if (machine->events.speaker != nullptr) {
            machine->events.speaker(machine->events.context, frequency);
        }
    }
}

int dos_machine_speaker_frequency(const DosMachine *machine) {
    return dos_devices_speaker_frequency(&machine->devices);
}

uint16_t dos_machine_port_in(DosMachine *machine, uint16_t port, bool is_word) {
    if (dos_devices_is_stateful_port(port)) {
        dos_machine_note_soft_state(machine);
    }
    return dos_devices_port_in(&machine->devices, &machine->palette, port, is_word,
                               dos_machine_virtual_time(machine));
}

static void port_out(DosMachine *machine, uint16_t port, uint16_t value, bool is_word) {
    if (dos_devices_is_stateful_port(port)) {
        dos_machine_note_soft_state(machine);
    }
    if (dos_devices_writes_palette(&machine->devices, port)) {
        if (is_recording_flow(machine)) {
            dos_flow_note_palette(machine->flow, true);
        }
        dos_machine_note_palette(machine);
    }
    dos_devices_port_out(&machine->devices, &machine->palette, port, value, is_word,
                         dos_machine_virtual_time(machine));
    if (port == 0x61 || (port >= 0x40 && port <= 0x43)) {
        speaker_update(machine);
    }
}

/* ------------------------------------------------------------------ native interrupts */

static bool vector_is_stub(DosMachine *machine, uint8_t number) {
    DosCpu *cpu = &machine->cpu;
    return dos_cpu_read16(cpu, 0, number * 4u) == DOS_STUB_OFFSET + number
           && dos_cpu_read16(cpu, 0, number * 4u + 2) == DOS_STUB_SEGMENT;
}

/* Runs interrupt `number` in C. False if execution must stop (machine->halt says why). */
static bool native_interrupt(DosMachine *machine, uint8_t number) {
    DosCpu *cpu = &machine->cpu;
    dos_machine_note_soft_state(machine);
    if (number == 0x21 && machine->journaling) {
        const char *effect = dos_kernel_irreversible_effect(machine);
        if (effect != nullptr) {
            char barrier[96];
            snprintf(barrier, sizeof barrier, "INT 21h/%02Xh (%s)", dos_cpu_reg8(cpu, AH), effect);
            dos_machine_note_barrier(machine, barrier);
        }
    }

    switch (number) {
    case 0x21:
        return dos_kernel_int21(machine);
    case 0x10:
        return dos_bios_int10(machine);
    case 0x16:
        return dos_bios_int16(machine);
    case 0x1A:
        return dos_bios_int1a(machine);
    case 0x15:
        return dos_bios_int15(machine);
    case 0x20:
        if (dos_kernel_check_psp_exit(machine, "INT 20h")) {
            dos_machine_halt_exit(machine, 0, "");
        }
        return false;
    case 0x08:                      /* IRQ0: the BIOS counts the tick and calls INT 1Ch */
        dos_bios_timer_tick(machine);
        dos_devices_end_of_interrupt(&machine->devices, 0);
        machine->chain = 0x1C;
        return true;
    case 0x09:                      /* IRQ1 */
        dos_bios_keyboard_irq(machine);
        dos_devices_end_of_interrupt(&machine->devices, 1);
        return true;
    case 0x24:                      /* critical error: fail the call */
        dos_cpu_set_reg8(cpu, AL, 3);
        return true;
    case 0x1C: case 0x28: case 0x2F: case 0x17: case 0x1B: case 0x23:
        return true;                /* hooks and services that do nothing here */
    case 0x29:                      /* fast console output */
        dos_bios_tty(machine, dos_cpu_reg8(cpu, AL), -1);
        return true;
    case 0x33:                      /* mouse: AX=0 (reset) answers "no mouse" */
        return true;
    case 0x11:                      /* equipment list */
        dos_cpu_set_reg16(cpu, DOS_AX, dos_cpu_read16(cpu, 0x40, 0x10));
        return true;
    case 0x12:                      /* conventional memory in KiB */
        dos_cpu_set_reg16(cpu, DOS_AX, 640);
        return true;
    case 0x00:
        dos_machine_halt_fault(machine, "divide", true,
                               "divisao por zero, ou quociente que nao cabe no registrador "
                               "de destino (INT 0)");
        return false;
    case 0x03:
        dos_machine_halt_trap(machine);
        return false;
    case 0x04:
        dos_machine_halt_fault(machine, "overflow", false,
                               "INTO com OF=1: overflow aritmetico (INT 4)");
        return false;
    case 0x05:
        dos_machine_halt_fault(machine, "bound", true, "BOUND: indice fora dos limites (INT 5)");
        return false;
    case 0x06:
        dos_machine_halt_fault(machine, "invalid", true, "opcode invalido (INT 6)");
        return false;
    default:
        dos_machine_halt_fault(machine, "unsupported", true,
                               "INT %02Xh sem tratador: o emulador nao implementa esta "
                               "interrupcao e o programa nao instalou um vetor para ela",
                               number);
        return false;
    }
}

/* A handler asked for another interrupt after it (INT 8 calls INT 1Ch). */
static bool after_native(DosMachine *machine) {
    if (machine->chain < 0) {
        return true;
    }
    uint8_t number = (uint8_t)machine->chain;
    machine->chain = -1;
    return dos_cpu_interrupt(&machine->cpu, number);
}

/* Execution reached the stub F000:1000+n: the program chained to the original vector. The
   handler runs, then the stub's IRET returns to the interrupted code, keeping the
   arithmetic flags the handler set. */
static bool stub_call(DosMachine *machine, uint8_t number) {
    DosCpu *cpu = &machine->cpu;
    cpu->start_cs = cpu->segments[DOS_CS];
    cpu->start_ip = cpu->ip;
    machine->chain = -1;
    machine->in_stub = true;
    bool handled = native_interrupt(machine, number);
    machine->in_stub = false;
    if (!handled) {
        return false;
    }
    uint16_t ip = dos_cpu_pop16(cpu);
    uint16_t cs = dos_cpu_pop16(cpu);
    uint16_t flags = dos_cpu_pop16(cpu);
    cpu->ip = ip;
    cpu->segments[DOS_CS] = cs;
    cpu->flags = (uint16_t)((flags & ~DOS_FLAGS_ARITHMETIC & DOS_FLAGS_WRITABLE)
                            | (cpu->flags & DOS_FLAGS_ARITHMETIC) | 0x0002);
    cpu->instruction_count += 1;
    return after_native(machine);
}

/* ------------------------------------------------------------------ the CPU's bus */

static DosInterruptResult bus_interrupt(void *context, uint8_t number) {
    DosMachine *machine = context;
    if (!vector_is_stub(machine, number)) {
        return DOS_INTERRUPT_DELIVER;
    }
    machine->chain = -1;
    if (!native_interrupt(machine, number) || !after_native(machine)) {
        return DOS_INTERRUPT_STOP;
    }
    return DOS_INTERRUPT_HANDLED;
}

static uint16_t bus_port_in(void *context, uint16_t port, bool is_word) {
    return dos_machine_port_in(context, port, is_word);
}

static void bus_port_out(void *context, uint16_t port, uint16_t value, bool is_word) {
    port_out(context, port, value, is_word);
}

static void bus_before_read(void *context, uint32_t linear) {
    DosMachine *machine = context;
    if (is_watched(machine, linear)) {
        watch_access(machine, linear, true);
    }
}

static void bus_before_write(void *context, uint32_t linear) {
    before_write(context, linear, true);
}

/* The memory hooks cost a call per byte, so they are on only while something needs them. */
static void update_memory_hooks(DosMachine *machine) {
    bool hook_writes = machine->history_enabled || machine->has_write_watches
                       || is_recording_flow(machine);
    machine->cpu.bus.before_write = hook_writes ? bus_before_write : nullptr;
    machine->cpu.bus.before_read = machine->has_read_watches ? bus_before_read : nullptr;
}

/* ------------------------------------------------------------------ IRQs */

/* Delivers IRQ `irq` through its vector. A program's own handler keeps the IRQ in service
   until it sends the EOI; the native ones end it themselves. */
static bool deliver_irq(DosMachine *machine, int irq) {
    DosCpu *cpu = &machine->cpu;
    uint8_t vector = (uint8_t)(8 + irq);
    const uint8_t *entry = machine->memory + vector * 4;
    bool native = (entry[0] | entry[1] << 8) == DOS_STUB_OFFSET + vector
                  && (entry[2] | entry[3] << 8) == DOS_STUB_SEGMENT;
    if (!native) {
        machine->devices.pic_in_service |= (uint8_t)(1u << irq);
    }
    cpu->start_cs = cpu->segments[DOS_CS];
    cpu->start_ip = cpu->ip;
    return dos_cpu_interrupt(cpu, vector);
}

static bool take_hw_key(DosMachine *machine, uint8_t *byte) {
    mutex_lock(&machine->lock);
    bool available = machine->hw_key_count > 0;
    if (available) {
        *byte = machine->hw_keys[machine->hw_key_first];
        machine->hw_key_first = (machine->hw_key_first + 1) % DOS_HW_KEY_QUEUE_CAPACITY;
        machine->hw_key_count -= 1;
    }
    mutex_unlock(&machine->lock);
    return available;
}

static bool has_hw_key(DosMachine *machine) {
    mutex_lock(&machine->lock);
    bool available = machine->hw_key_count > 0;
    mutex_unlock(&machine->lock);
    return available;
}

/* A hardware key reaches port 60h; the history can give it back to the queue. */
static void latch_hw_key(DosMachine *machine) {
    uint8_t byte;
    if (!take_hw_key(machine, &byte)) {
        return;
    }
    if (machine->journaling) {
        record(machine, RECORD_HW_KEY, &byte, 1);
    }
    machine->devices.last_scan = byte;
    machine->devices.port60_full = true;
}

/* Between instructions: the timer (IRQ0, at channel 0's rate) and the keyboard (IRQ1). */
static bool poll_irqs(DosMachine *machine) {
    DosDevices *devices = &machine->devices;
    bool interrupts_on = machine->cpu.flags & DOS_FLAG_IF;
    if (machine->timer) {
        double elapsed = dos_machine_virtual_time(machine) - devices->irq0_start;
        int64_t due = (int64_t)(elapsed * dos_devices_irq0_rate(devices));
        if (due > devices->irq0_ticks && interrupts_on && dos_devices_irq_allowed(devices, 0)) {
            dos_machine_note_soft_state(machine);
            /* Far behind (the program was paused): no burst of IRQ0s. */
            int64_t next = devices->irq0_ticks + 1;
            devices->irq0_ticks = next > due - 64 ? next : due - 64;
            return deliver_irq(machine, 0);
        }
    }
    if (!has_hw_key(machine)) {
        return true;
    }
    if (interrupts_on && dos_devices_irq_allowed(devices, 1)) {
        dos_machine_note_soft_state(machine);
        latch_hw_key(machine);
        return deliver_irq(machine, 1);
    }
    bool irq1_masked = (devices->pic_mask >> 1) & 1;
    if (irq1_masked && !devices->port60_full) {
        /* The program polls port 60h itself (bit 0 of port 64h). */
        dos_machine_note_soft_state(machine);
        latch_hw_key(machine);
    }
    return true;
}

/* ------------------------------------------------------------------ life */

/* Vector table, BIOS data area, ROM fonts and the text screen of a machine just switched on. */
static void init_bios(DosMachine *machine) {
    uint8_t *memory = machine->memory;
    for (int n = 0; n < 256; n++) {
        uint16_t offset = (uint16_t)(DOS_STUB_OFFSET + n);
        memory[n * 4] = (uint8_t)offset;
        memory[n * 4 + 1] = (uint8_t)(offset >> 8);
        memory[n * 4 + 2] = (uint8_t)DOS_STUB_SEGMENT;
        memory[n * 4 + 3] = (uint8_t)(DOS_STUB_SEGMENT >> 8);
        memory[DOS_STUB_LINEAR + n] = 0xCF;     /* IRET, for whoever reads the stub */
    }

    uint32_t rom = (uint32_t)DOS_ROM_FONT_SEGMENT << 4;
    uint8_t font8x16[DOS_FONT_8X16_SIZE];
    if (dos_font_load_8x16(font8x16)) {
        memcpy(memory + rom, font8x16, sizeof font8x16);
    }
    machine->has_font8x8 = dos_font_load_8x8(machine->font8x8);
    if (machine->has_font8x8) {
        memcpy(memory + rom + 0x1000, machine->font8x8, sizeof machine->font8x8);
        /* INT 43h: the 8x8 font for 00h-7Fh; INT 1Fh: for 80h-FFh. */
        dos_cpu_write16(&machine->cpu, 0, 0x43 * 4, 0x1000);
        dos_cpu_write16(&machine->cpu, 0, 0x43 * 4 + 2, DOS_ROM_FONT_SEGMENT);
        dos_cpu_write16(&machine->cpu, 0, 0x1F * 4, 0x1400);
        dos_cpu_write16(&machine->cpu, 0, 0x1F * 4 + 2, DOS_ROM_FONT_SEGMENT);
    }

    dos_machine_set_bda16(machine, 0x10, 0x0021);   /* equipment: 80x25 colour, 1 floppy */
    dos_machine_set_bda16(machine, 0x13, 640);      /* conventional memory in KiB */
    dos_bios_set_text_mode(machine, 3, true);
}

void dos_machine_init(DosMachine *machine, Str cwd, bool timer, bool blocking_input) {
    memset(machine, 0, sizeof *machine);
    arena_init(&machine->arena, 64 * 1024);
    machine->cwd = str_copy(&machine->arena, cwd);
    machine->timer = timer;
    machine->blocking_input = blocking_input;
    str_builder_init(&machine->output, &machine->arena);

    DosBus bus = {
        .context = machine,
        .interrupt = bus_interrupt,
        .port_in = bus_port_in,
        .port_out = bus_port_out,
    };
    dos_cpu_init(&machine->cpu, machine->memory, bus);
    dos_devices_init(&machine->devices);
    dos_devices_default_palette(&machine->palette);
    mutex_init(&machine->lock);
    condition_init(&machine->key_arrived);
    atomic_init(&machine->stop_requested, false);
    atomic_init(&machine->waiting_input, false);

    machine->exit_code = -1;
    machine->load_segment = DOS_PSP_SEGMENT;
    machine->stack_top_segment = DOS_PSP_SEGMENT;
    machine->stack_top_offset = 0x10000;
    machine->chain = -1;
    machine->pending_scan = -1;
    machine->dta_segment = DOS_PSP_SEGMENT;
    machine->dta_offset = 0x80;
    machine->wall_start = -1;
    init_bios(machine);
}

void dos_machine_free(DosMachine *machine) {
    if (machine->flow != nullptr) {
        dos_flow_free(machine->flow);
        machine->flow = nullptr;
    }
    dos_kernel_close_files(machine);
    if (machine->history_enabled) {
        dos_history_free(&machine->history);
        machine->history_enabled = false;
    }
    arena_free(&machine->arena);
}

/* ------------------------------------------------------------------ loading */

static void write16(DosMachine *machine, uint32_t linear, uint16_t value) {
    machine->memory[linear] = (uint8_t)value;
    machine->memory[linear + 1] = (uint8_t)(value >> 8);
}

/* The PSP (command tail included), the environment and the memory block of a new program. */
static void setup_psp(DosMachine *machine, Str args, Str name) {
    DosCpu *cpu = &machine->cpu;
    for (int r = 0; r < 8; r++) {
        cpu->regs[r] &= 0xFFFF;
    }
    cpu->segments[DOS_FS] = 0;
    cpu->segments[DOS_GS] = 0;
    cpu->used_32bit = false;

    uint8_t *psp = machine->memory + ((uint32_t)DOS_PSP_SEGMENT << 4);
    memset(psp, 0, 0x100);
    memcpy(psp, "\xCD\x20", 2);                     /* INT 20h: a RET to PSP:0000 exits */
    write16(machine, ((uint32_t)DOS_PSP_SEGMENT << 4) + 0x02, DOS_MEMORY_TOP);
    memcpy(psp + 0x50, "\xCD\x21\xCB", 3);          /* INT 21h / RETF */
    write16(machine, ((uint32_t)DOS_PSP_SEGMENT << 4) + 0x2C, DOS_ENV_SEGMENT);
    memset(psp + 0x5C, ' ', 12);                    /* two empty FCBs */
    psp[0x5C] = 0;
    memset(psp + 0x6C, ' ', 12);
    psp[0x6C] = 0;

    /* Command tail at 80h: length, the arguments (with a leading blank, as COMMAND.COM
       leaves it), then CR. */
    Arena scratch;
    arena_init(&scratch, 1024);
    Str tail = args;
    if (args.length > 0 && args.data[0] != ' ') {
        tail = str_format(&scratch, " %.*s", STR_PRINT(args));
    }
    tail = dos_cp437_from_utf8(&scratch, tail);
    size_t tail_length = tail.length < 126 ? tail.length : 126;
    psp[0x80] = (uint8_t)tail_length;
    memcpy(psp + 0x81, tail.data, tail_length);
    psp[0x81 + tail_length] = 0x0D;

    /* Environment: two variables, then the program's full name after the count word. */
    Str program = dos_cp437_from_utf8(&scratch, name);
    StrBuilder env;
    str_builder_init(&env, &scratch);
    static const char variables[] = "COMSPEC=C:\\COMMAND.COM\0PATH=C:\\\0\0\x01\0C:\\";
    str_builder_append(&env, (Str){ variables, sizeof variables - 1 });
    for (size_t i = 0; i < program.length; i++) {
        unsigned char c = (unsigned char)program.data[i];
        str_builder_append_char(&env, c >= 0x80 ? '?' : (c >= 'a' && c <= 'z') ? (char)(c - 32)
                                                                                : (char)c);
    }
    str_builder_append_char(&env, '\0');
    memcpy(machine->memory + ((uint32_t)DOS_ENV_SEGMENT << 4), env.data, env.length);
    arena_free(&scratch);

    machine->block_count = 1;
    machine->blocks[0] = (DosMemoryBlock){ DOS_PSP_SEGMENT, DOS_MEMORY_TOP - DOS_PSP_SEGMENT };
}

/* Registers as DOS leaves them for a new program: AX CX DX BX SP BP SI DI. */
static void set_start_registers(DosCpu *cpu, const uint16_t values[8]) {
    for (int r = 0; r < 8; r++) {
        cpu->regs[r] = values[r];
    }
    cpu->flags = 0x0202;
}

bool dos_machine_load_com(DosMachine *machine, const uint8_t *data, size_t length, Str args,
                          Str name, Error *error) {
    if (length > 0xFF00 - 2) {
        error_set(error, "programa .COM grande demais (%zu bytes; o limite e 65278)", length);
        return false;
    }
    DosCpu *cpu = &machine->cpu;
    setup_psp(machine, args, name);
    memcpy(machine->memory + ((uint32_t)DOS_PSP_SEGMENT << 4) + 0x100, data, length);
    machine->program_size = (uint32_t)length;
    machine->is_exe = false;
    cpu->segments[DOS_ES] = DOS_PSP_SEGMENT;
    cpu->segments[DOS_CS] = DOS_PSP_SEGMENT;
    cpu->segments[DOS_SS] = DOS_PSP_SEGMENT;
    cpu->segments[DOS_DS] = DOS_PSP_SEGMENT;
    cpu->ip = 0x100;
    set_start_registers(cpu, (const uint16_t[8]){ 0, 0x00FF, DOS_PSP_SEGMENT, 0, 0xFFFE, 0x091C,
                                                  0x0100, 0xFFFE });
    /* A word 0000h on the stack: RET from the program goes to PSP:0000, INT 20h. */
    write16(machine, ((uint32_t)DOS_PSP_SEGMENT << 4) + 0xFFFE, 0);
    machine->stack_top_segment = DOS_PSP_SEGMENT;
    machine->stack_top_offset = 0x10000;
    machine->exited = false;
    machine->exit_code = -1;
    return true;
}

/* An MZ program: the image at PSP+10h, relocations added to that segment, CS:IP and SS:SP
   from the header, DS = ES = PSP (the program loads its own data segment). */
bool dos_machine_load_exe(DosMachine *machine, const uint8_t *data, size_t length, Str args,
                          Str name, Error *error) {
    DosMzHeader header;
    if (!dos_mz_parse(data, length, &header, error)) {
        return false;
    }
    size_t image_start = (size_t)header.header_paragraphs * 16;
    size_t image_length = header.size > image_start ? header.size - image_start : 0;
    uint16_t load = DOS_PSP_SEGMENT + 0x10;
    uint32_t paragraphs = (uint32_t)((image_length + 15) / 16) + header.min_alloc;
    if (load + paragraphs > DOS_MEMORY_TOP) {
        error_set(error, "programa .EXE grande demais para a memoria convencional (%u bytes)",
                  paragraphs * 16);
        return false;
    }

    DosCpu *cpu = &machine->cpu;
    setup_psp(machine, args, name);
    uint32_t base = (uint32_t)load << 4;
    memcpy(machine->memory + base, data + image_start, image_length);
    memset(machine->memory + base + image_length, 0, paragraphs * 16 - image_length);
    for (int i = 0; i < header.relocation_count; i++) {
        uint16_t segment;
        uint16_t offset;
        dos_mz_relocation(data, &header, i, &segment, &offset);
        uint32_t linear = ((((uint32_t)load + segment) << 4) + offset) & (DOS_MEMORY_SIZE - 1);
        uint32_t next = (linear + 1) & (DOS_MEMORY_SIZE - 1);
        uint16_t word = (uint16_t)(machine->memory[linear] | machine->memory[next] << 8);
        word = (uint16_t)(word + load);
        machine->memory[linear] = (uint8_t)word;
        machine->memory[next] = (uint8_t)(word >> 8);
    }

    machine->program_size = (uint32_t)image_length;
    machine->is_exe = true;
    machine->load_segment = load;
    cpu->segments[DOS_ES] = DOS_PSP_SEGMENT;
    cpu->segments[DOS_DS] = DOS_PSP_SEGMENT;
    cpu->segments[DOS_SS] = (uint16_t)(load + header.ss);
    cpu->segments[DOS_CS] = (uint16_t)(load + header.cs);
    cpu->ip = header.ip;
    set_start_registers(cpu, (const uint16_t[8]){ 0, 0x00FF, DOS_PSP_SEGMENT, 0, header.sp,
                                                  0x091C, 0, 0 });
    machine->stack_top_segment = cpu->segments[DOS_SS];
    machine->stack_top_offset = header.sp;
    machine->exited = false;
    machine->exit_code = -1;
    return true;
}

static bool is_path_separator(char c) {
    return c == '\\' || c == '/';
}

bool dos_machine_load_program_file(DosMachine *machine, Str path, Str args, Error *error) {
    Arena scratch;
    arena_init(&scratch, 64 * 1024);
    Str contents;
    if (!file_read_all(&scratch, path, &contents, error)) {
        arena_free(&scratch);
        return false;
    }
    size_t name_start = path.length;
    while (name_start > 0 && !is_path_separator(path.data[name_start - 1])) {
        name_start -= 1;
    }
    Str name = str_slice(path, name_start, path.length);
    const uint8_t *data = (const uint8_t *)contents.data;
    bool is_mz = contents.length >= 2 && ((data[0] == 'M' && data[1] == 'Z')
                                          || (data[0] == 'Z' && data[1] == 'M'));
    bool loaded = is_mz ? dos_machine_load_exe(machine, data, contents.length, args, name, error)
                        : dos_machine_load_com(machine, data, contents.length, args, name, error);
    arena_free(&scratch);
    return loaded;
}

/* ------------------------------------------------------------------ running */

static bool has_bit(const uint8_t *bits, uint32_t linear) {
    return (bits[linear >> 3] >> (linear & 7)) & 1;
}

/* An interrupt breakpoint: stops before INT n (when AH matches, if it was given). */
static bool int_break_at(DosMachine *machine, uint32_t linear) {
    if (machine->memory[linear] != 0xCD) {
        return false;
    }
    uint8_t number = machine->memory[(linear + 1) & (DOS_MEMORY_SIZE - 1)];
    uint8_t ah = dos_cpu_reg8(&machine->cpu, AH);
    for (int i = 0; i < machine->int_break_count; i++) {
        const DosIntBreak *candidate = &machine->int_breaks[i];
        if (candidate->number == number && (candidate->ah < 0 || candidate->ah == ah)) {
            machine->has_int_hit = true;
            machine->int_hit = *candidate;
            return true;
        }
    }
    return false;
}

static DosRunStop run_stop(DosStopReason reason) {
    return (DosRunStop){ .reason = reason, .exit_code = -1 };
}

/* Turns the halt a handler recorded into the reason the run stops. */
static DosRunStop stop_for_halt(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    DosHalt *halt = &machine->halt;
    DosRunStop stop = run_stop(DOS_STOP_FAULT);
    bool finished = halt->kind == DOS_HALT_EXIT || halt->kind == DOS_HALT_TRAP
                    || ((halt->kind == DOS_HALT_FAULT || halt->kind == DOS_HALT_NONE)
                        && !halt->rewind);
    if (finished && is_recording_flow(machine)) {
        dos_flow_end_instruction(machine->flow, cpu->fetched);
    }
    switch (halt->kind) {
    case DOS_HALT_EXIT:
        machine->exited = true;
        machine->exit_code = halt->exit_code;
        snprintf(machine->exit_note, sizeof machine->exit_note, "%s", halt->message);
        dos_kernel_close_files(machine);
        if (finished && is_recording_flow(machine)) {
            dos_machine_stop_flow(machine);     /* the program has no future to record */
        }
        stop = run_stop(DOS_STOP_EXITED);
        stop.exit_code = halt->exit_code;
        snprintf(stop.message, sizeof stop.message, "%s", halt->message);
        break;
    case DOS_HALT_NEED_INPUT:
        drop_partial_instruction(machine);
        cpu->segments[DOS_CS] = cpu->start_cs;
        cpu->ip = cpu->start_ip;
        stop = run_stop(halt->interrupted ? DOS_STOP_INTERRUPTED : DOS_STOP_INPUT);
        break;
    case DOS_HALT_TRAP:
        stop = run_stop(DOS_STOP_INT3);
        break;
    case DOS_HALT_FAULT:
    case DOS_HALT_NONE:
        if (halt->rewind) {
            drop_partial_instruction(machine);
            cpu->segments[DOS_CS] = cpu->start_cs;
            cpu->ip = cpu->start_ip;
        }
        stop.fault_kind = halt->fault_kind;
        snprintf(stop.message, sizeof stop.message, "%s", halt->message);
        break;
    }
    halt->kind = DOS_HALT_NONE;
    return stop;
}

/* The run loop; dos_machine_run wraps it with the clock. */
static DosRunStop run_loop(DosMachine *machine, uint64_t limit, bool skip_breakpoint,
                           DosRunUntil until) {
    DosCpu *cpu = &machine->cpu;
    bool first = skip_breakpoint;
    for (uint64_t count = 1;; count++) {
        uint32_t linear = dos_cpu_linear(cpu->segments[DOS_CS], cpu->ip);
        if (!first) {
            if (machine->breakpoint_count > 0 && has_bit(machine->breakpoint_bits, linear)) {
                return run_stop(DOS_STOP_BREAKPOINT);
            }
            if (machine->int_break_count > 0 && int_break_at(machine, linear)) {
                return run_stop(DOS_STOP_INTBREAK);
            }
        }
        first = false;

        if (machine->history_enabled) {
            dos_history_begin(&machine->history, cpu);
            machine->journaling = true;
            machine->soft_state_noted = false;
            machine->palette_noted = false;
        }
        bool is_stub = linear >= DOS_STUB_LINEAR && linear < DOS_STUB_LINEAR + 256;
        bool is_recording = is_recording_flow(machine);
        if (is_recording) {
            dos_flow_begin_instruction(machine->flow, cpu->segments[DOS_CS], cpu->ip, is_stub);
        }
        if (is_stub) {
            if (!stub_call(machine, (uint8_t)(linear - DOS_STUB_LINEAR))) {
                return stop_for_halt(machine);
            }
        } else {
            DosStepResult result = dos_cpu_step(cpu);
            if (result == DOS_STEP_STOPPED) {
                return stop_for_halt(machine);
            }
            if (result == DOS_STEP_FAULT) {
                drop_partial_instruction(machine);
                DosRunStop stop = run_stop(DOS_STOP_FAULT);
                stop.fault_kind = dos_cpu_fault_kind_name(cpu->fault.kind);
                snprintf(stop.message, sizeof stop.message, "%s", cpu->fault.message);
                return stop;
            }
        }
        if (is_recording) {
            dos_flow_end_instruction(machine->flow, cpu->fetched);
        }

        if (machine->has_watch_hit) {
            return run_stop(DOS_STOP_WATCH);
        }
        if (limit != 0 && count >= limit) {
            return run_stop(DOS_STOP_STEP);
        }
        if (until.should_stop != nullptr && until.should_stop(until.context)) {
            return run_stop(DOS_STOP_STEP);
        }
        if ((count & 0xFF) == 0) {
            if (atomic_load(&machine->stop_requested)) {
                return run_stop(DOS_STOP_INTERRUPTED);
            }
            if (!poll_irqs(machine)) {
                return stop_for_halt(machine);
            }
            if (machine->speed != 0) {
                throttle(machine);
            }
        }
    }
}

DosRunStop dos_machine_run(DosMachine *machine, uint64_t limit, bool skip_breakpoint,
                           DosRunUntil until) {
    if (machine->exited) {
        DosRunStop stop = run_stop(DOS_STOP_EXITED);
        stop.exit_code = machine->exit_code;
        return stop;
    }
    machine->has_watch_hit = false;
    machine->has_int_hit = false;
    atomic_store(&machine->stop_requested, false);

    /* The clock resumes where the timer ticks left it. */
    machine->clock_base = machine->devices.irq0_start
                          + (double)machine->devices.irq0_ticks
                                / dos_devices_irq0_rate(&machine->devices);
    machine->wall_start = clock_seconds();
    machine->ips_wall = machine->wall_start;
    machine->ips_count = machine->cpu.instruction_count;

    DosRunStop stop = run_loop(machine, limit, skip_breakpoint, until);

    machine->journaling = false;
    machine->clock_base = dos_machine_virtual_time(machine);
    machine->wall_start = -1;
    return stop;
}

void dos_machine_interrupt(DosMachine *machine) {
    atomic_store(&machine->stop_requested, true);
    mutex_lock(&machine->lock);
    condition_wake_all(&machine->key_arrived);
    mutex_unlock(&machine->lock);
}

/* ------------------------------------------------------------------ debugging */

static void set_bit(uint8_t *bits, uint32_t linear, bool value) {
    if (value) {
        bits[linear >> 3] |= (uint8_t)(1u << (linear & 7));
    } else {
        bits[linear >> 3] &= (uint8_t)~(1u << (linear & 7));
    }
}

void dos_machine_set_breakpoint(DosMachine *machine, uint32_t linear, bool enabled) {
    linear &= DOS_MEMORY_SIZE - 1;
    if (has_bit(machine->breakpoint_bits, linear) != enabled) {
        set_bit(machine->breakpoint_bits, linear, enabled);
        machine->breakpoint_count += enabled ? 1 : -1;
    }
}

bool dos_machine_has_breakpoint(const DosMachine *machine, uint32_t linear) {
    return has_bit(machine->breakpoint_bits, linear & (DOS_MEMORY_SIZE - 1));
}

void dos_machine_clear_breakpoints(DosMachine *machine) {
    memset(machine->breakpoint_bits, 0, sizeof machine->breakpoint_bits);
    machine->breakpoint_count = 0;
}

static bool watch_covers(const DosWatch *watch, uint32_t linear) {
    return ((linear - watch->start) & (DOS_MEMORY_SIZE - 1)) < watch->size;
}

/* The watch that owns a byte: the last one set that covers it. */
static bool owner_of(const DosMachine *machine, uint32_t linear, const DosWatch **owner) {
    for (int i = machine->watch_count - 1; i >= 0; i--) {
        if (watch_covers(&machine->watches[i], linear)) {
            *owner = &machine->watches[i];
            return true;
        }
    }
    return false;
}

void dos_machine_set_watches(DosMachine *machine, const DosWatch *watches, int count) {
    machine->watch_count = count < DOS_MAX_WATCHES ? count : DOS_MAX_WATCHES;
    memcpy(machine->watches, watches, (size_t)machine->watch_count * sizeof watches[0]);
    memset(machine->watched_bits, 0, sizeof machine->watched_bits);
    machine->has_read_watches = false;
    machine->has_write_watches = false;
    for (int i = 0; i < machine->watch_count; i++) {
        const DosWatch *watch = &machine->watches[i];
        for (uint32_t k = 0; k < watch->size && k < DOS_MEMORY_SIZE; k++) {
            set_bit(machine->watched_bits, (watch->start + k) & (DOS_MEMORY_SIZE - 1), true);
        }
        machine->has_read_watches |= (watch->kind & DOS_WATCH_READ) != 0;
        machine->has_write_watches |= (watch->kind & DOS_WATCH_WRITE) != 0;
    }
    update_memory_hooks(machine);
}

int dos_machine_watch_at(const DosMachine *machine, uint32_t linear, DosWatchKind *kind) {
    const DosWatch *watch;
    if (!owner_of(machine, linear & (DOS_MEMORY_SIZE - 1), &watch)) {
        return -1;
    }
    *kind = watch->kind;
    return watch->id;
}

void dos_machine_set_int_breaks(DosMachine *machine, const DosIntBreak *breaks, int count) {
    machine->int_break_count = count < DOS_MAX_INT_BREAKS ? count : DOS_MAX_INT_BREAKS;
    memcpy(machine->int_breaks, breaks, (size_t)machine->int_break_count * sizeof breaks[0]);
}

void dos_machine_enable_history(DosMachine *machine, size_t capacity) {
    if (machine->history_enabled) {
        dos_history_free(&machine->history);
    }
    machine->history_enabled = capacity > 0;
    machine->journaling = false;
    if (machine->history_enabled) {
        /* Room for about 256 bytes of records per instruction, and never less than a few
           screens' worth. */
        size_t journal_size = capacity * 256 > 4u << 20 ? capacity * 256 : 4u << 20;
        dos_history_init(&machine->history, capacity, journal_size);
    }
    update_memory_hooks(machine);
}

/* The text of the first barrier record in the entry, or false. */
static bool find_barrier(const DosMachine *machine, const DosHistoryEntry *entry, char *text,
                         size_t capacity) {
    DosHistoryRecord walk;
    bool more = dos_history_first_record(&machine->history, entry, &walk);
    while (more) {
        if (walk.kind == RECORD_BARRIER) {
            size_t size = walk.size < capacity - 1 ? walk.size : capacity - 1;
            dos_history_read(&machine->history, walk.payload, text, size);
            text[size] = '\0';
            return true;
        }
        more = dos_history_next_record(&machine->history, entry, &walk);
    }
    return false;
}

const char *dos_machine_undo(DosMachine *machine) {
    if (!machine->history_enabled) {
        return "o historico esta desligado";
    }
    const DosHistoryEntry *entry = dos_history_entry(&machine->history, 1);
    if (entry == nullptr) {
        return "o historico acabou: nao ha instrucao anterior guardada";
    }
    char barrier[128];
    if (find_barrier(machine, entry, barrier, sizeof barrier)) {
        snprintf(machine->undo_refusal, sizeof machine->undo_refusal,
                 "a instrucao anterior teve efeito no disco que nao volta: %s", barrier);
        return machine->undo_refusal;
    }
    if (is_recording_flow(machine)) {
        dos_machine_stop_flow(machine);
    }
    undo_newest(machine);
    return nullptr;
}

size_t dos_machine_history_count(const DosMachine *machine) {
    return machine->history_enabled ? machine->history.count : 0;
}

bool dos_machine_history_at(const DosMachine *machine, size_t index_from_end, uint16_t *cs,
                            uint16_t *ip) {
    if (!machine->history_enabled) {
        return false;
    }
    const DosHistoryEntry *entry = dos_history_entry(&machine->history, index_from_end);
    if (entry == nullptr) {
        return false;
    }
    *cs = entry->cpu.segments[DOS_CS];
    *ip = entry->cpu.ip;
    return true;
}

/* The write watch owning one of `size` bytes from `linear`, or -1. */
static int write_watch_in(const DosMachine *machine, uint32_t linear, size_t size) {
    for (size_t k = 0; k < size; k++) {
        DosWatchKind kind;
        int id = dos_machine_watch_at(machine, linear + (uint32_t)k, &kind);
        if (id >= 0 && (kind & DOS_WATCH_WRITE)) {
            return id;
        }
    }
    return -1;
}

int dos_machine_watch_written_by_last(const DosMachine *machine) {
    if (!machine->history_enabled || machine->watch_count == 0) {
        return -1;
    }
    const DosHistoryEntry *entry = dos_history_entry(&machine->history, 1);
    if (entry == nullptr) {
        return -1;
    }
    DosHistoryRecord walk;
    bool more = dos_history_first_record(&machine->history, entry, &walk);
    while (more) {
        if (walk.kind == RECORD_BYTE || walk.kind == RECORD_BLOCK) {
            uint32_t linear;
            dos_history_read(&machine->history, walk.payload, &linear, 4);
            size_t size = walk.kind == RECORD_BYTE ? 1 : walk.size - 4;
            int id = write_watch_in(machine, linear, size);
            if (id >= 0) {
                return id;
            }
        }
        more = dos_history_next_record(&machine->history, entry, &walk);
    }
    return -1;
}

/* ------------------------------------------------------------------ TimeFlow */

void dos_machine_start_flow(DosMachine *machine, size_t journal_size) {
    if (machine->flow == nullptr) {
        machine->flow = arena_alloc(&machine->arena, sizeof *machine->flow);
        memset(machine->flow, 0, sizeof *machine->flow);
    }
    dos_flow_start(machine->flow, machine->memory, &machine->palette.colors[0][0], journal_size);
    update_memory_hooks(machine);
}

void dos_machine_stop_flow(DosMachine *machine) {
    if (machine->flow != nullptr) {
        dos_flow_stop(machine->flow);
        update_memory_hooks(machine);
    }
}

bool dos_machine_is_recording_flow(const DosMachine *machine) {
    return is_recording_flow(machine);
}

const TfRecording *dos_machine_flow(DosMachine *machine) {
    if (machine->flow == nullptr) {
        return nullptr;
    }
    dos_flow_sync(machine->flow);
    return &machine->flow->recording;
}

/* ------------------------------------------------------------------ state */

uint32_t dos_machine_pc(const DosMachine *machine) {
    return dos_cpu_linear(machine->cpu.segments[DOS_CS], machine->cpu.ip);
}

size_t dos_machine_read(const DosMachine *machine, uint32_t linear, void *buffer, size_t size) {
    linear &= DOS_MEMORY_SIZE - 1;
    size_t available = DOS_MEMORY_SIZE - linear;
    size_t count = size < available ? size : available;
    memcpy(buffer, machine->memory + linear, count);
    return count;
}

void dos_machine_write(DosMachine *machine, uint32_t linear, const void *data, size_t size) {
    if (machine->history_enabled) {
        dos_history_clear(&machine->history);
    }
    linear &= DOS_MEMORY_SIZE - 1;
    size_t available = DOS_MEMORY_SIZE - linear;
    size_t count = size < available ? size : available;
    memcpy(machine->memory + linear, data, count);
    if (is_recording_flow(machine)) {
        dos_flow_debugger_write(machine->flow, linear, count);
    }
}

const char *dos_machine_error_text(int code) {
    switch (code) {
    case 1: return "funcao invalida";
    case 2: return "arquivo nao encontrado";
    case 3: return "caminho nao encontrado";
    case 4: return "arquivos abertos demais";
    case 5: return "acesso negado";
    case 6: return "handle invalido";
    case 8: return "memoria insuficiente";
    case 9: return "bloco de memoria invalido";
    case 12: return "modo de acesso invalido";
    default: return nullptr;
    }
}
