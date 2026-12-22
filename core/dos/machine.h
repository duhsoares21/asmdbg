/*
 * dos/machine.h — a PC running DOS, for .COM and .EXE programs: 1 MiB of memory, the CPU,
 * the devices, and a BIOS and DOS written in C.
 *
 * Memory layout:
 *     0000:0000  interrupt vector table; every vector points to a stub at F000:1000+n
 *     0040:0000  BIOS data area (video mode, cursor, timer count at 0040:006C)
 *     07F0:0000  environment (COMSPEC, PATH, program name)
 *     0800:0000  the program's PSP; a .COM loads at 0800:0100, an .EXE at 0810:0000
 *     A000:0000  mode 13h video (320x200, 256 colours)
 *     B800:0000  text screen (character, attribute)
 *     C000:0000  the VGA ROM fonts: 8x16 at C000:0000, 8x8 at C000:1000
 *     F000:1000  the interrupt stubs (IRET)
 *
 * An interrupt whose vector still points to its stub is handled natively inside the INT
 * instruction itself (dos/bios.c, dos/kernel.c), so stepping never enters the BIOS. If the
 * program installs its own handler (INT 21h/25h, or writing the vector table) the CPU jumps
 * there; if that handler chains to the old vector, execution reaches the stub and the
 * native handler runs there.
 *
 * dos_machine_run executes until a breakpoint, the end of the program, a fault, a stop
 * request, a missing key (without blocking input) or an instruction limit. It may run on
 * its own thread: dos_machine_interrupt, dos_machine_feed_key, dos_machine_key_event and
 * dos_machine_feed_text are safe to call from another thread while it runs.
 *
 * For the debugger the machine keeps an undo history (stepping backwards), watchpoints on
 * memory, breakpoints on addresses and on interrupt calls.
 *
 * Error and fault messages are shown to the user, so they are in Portuguese.
 */
#pragma once

#include <stdatomic.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/file.h"
#include "base/str.h"
#include "base/thread.h"
#include "dos/cpu.h"
#include "dos/devices.h"
#include "dos/flow.h"
#include "dos/history.h"

constexpr uint16_t DOS_PSP_SEGMENT = 0x0800;
constexpr uint16_t DOS_ENV_SEGMENT = 0x07F0;
constexpr uint16_t DOS_MEMORY_TOP = 0xA000;     /* first paragraph after the 640 KiB */
constexpr uint16_t DOS_STUB_SEGMENT = 0xF000;
constexpr uint16_t DOS_STUB_OFFSET = 0x1000;
constexpr uint32_t DOS_STUB_LINEAR = ((uint32_t)DOS_STUB_SEGMENT << 4) + DOS_STUB_OFFSET;
constexpr uint16_t DOS_TEXT_SEGMENT = 0xB800;
constexpr uint16_t DOS_VGA_SEGMENT = 0xA000;
constexpr uint32_t DOS_BDA = 0x400;
constexpr uint16_t DOS_ROM_FONT_SEGMENT = 0xC000;
constexpr int DOS_REFERENCE_IPS = 400000;   /* speed 100%: about a 4.77 MHz 8086 */
constexpr size_t DOS_HISTORY_DEFAULT = 50000;

constexpr int DOS_KEY_QUEUE_CAPACITY = 16384;
constexpr int DOS_HW_KEY_QUEUE_CAPACITY = 1024;
constexpr int DOS_LINE_CAPACITY = 255;          /* a line typed for INT 21h/0Ah or 3Fh */
constexpr int DOS_STDIN_CAPACITY = 128;         /* a typed line (126) plus CR LF */
constexpr int DOS_MAX_BLOCKS = 64;              /* memory blocks the program may allocate */
constexpr int DOS_MAX_FILES = 256;              /* handle numbers; files use 5..254 */
constexpr int DOS_MAX_WATCHES = 64;
constexpr int DOS_WATCH_OLD_CAPACITY = 256;
constexpr int DOS_MAX_INT_BREAKS = 64;
constexpr size_t DOS_STOP_MESSAGE_CAPACITY = 512;

/* ------------------------------------------------------------------ results and events */

/* Why dos_machine_run returned. */
typedef enum : uint8_t {
    DOS_STOP_BREAKPOINT,
    DOS_STOP_STEP,          /* the instruction limit, or the `until` function said so */
    DOS_STOP_EXITED,
    DOS_STOP_FAULT,
    DOS_STOP_INT3,
    DOS_STOP_INTERRUPTED,   /* dos_machine_interrupt */
    DOS_STOP_INPUT,         /* waiting for a key, without blocking input */
    DOS_STOP_WATCH,
    DOS_STOP_INTBREAK,
} DosStopReason;

typedef struct {
    DosStopReason reason;
    int exit_code;          /* DOS_STOP_EXITED */
    const char *fault_kind; /* DOS_STOP_FAULT: divide, overflow, bound, invalid, unsupported,
                               gp or dos */
    char message[DOS_STOP_MESSAGE_CAPACITY];    /* empty when there is none */
} DosRunStop;

/* Called on the machine's thread while it runs. Any of them may be nullptr. */
typedef struct {
    void *context;
    void (*output)(void *context, Str text);            /* program output, UTF-8 */
    void (*waiting_input)(void *context, bool waiting); /* blocked waiting for a key */
    void (*speaker)(void *context, int frequency);      /* Hz; 0 = silent */
} DosMachineEvents;

/* Optional stop condition for dos_machine_run, checked after every instruction. */
typedef struct {
    void *context;
    bool (*should_stop)(void *context);
} DosRunUntil;

typedef enum : uint8_t {
    DOS_WATCH_WRITE = 1,
    DOS_WATCH_READ = 2,
    DOS_WATCH_READ_WRITE = 3,
} DosWatchKind;

typedef struct {
    int id;
    uint32_t start;         /* linear */
    uint32_t size;
    DosWatchKind kind;
} DosWatch;

typedef struct {
    int id;
    uint32_t address;       /* the byte accessed */
    bool is_read;
    uint32_t size;          /* of the watched range */
    uint8_t old[DOS_WATCH_OLD_CAPACITY];    /* the range before the access (the first bytes,
                                               if it is larger) */
} DosWatchHit;

/* Stop before INT n, optionally only when AH has a given value. */
typedef struct {
    uint8_t number;
    int16_t ah;             /* -1 = any */
} DosIntBreak;

/* ------------------------------------------------------------------ state */

typedef struct {
    uint8_t ascii;
    uint8_t scan;
} DosKey;

typedef struct {
    uint16_t segment;       /* first paragraph after its control block */
    uint16_t paragraphs;
} DosMemoryBlock;

/* Why a native handler cut execution short; dos_machine_run turns it into a DosRunStop. */
typedef enum : uint8_t {
    DOS_HALT_NONE,
    DOS_HALT_EXIT,
    DOS_HALT_NEED_INPUT,
    DOS_HALT_TRAP,          /* INT 3 */
    DOS_HALT_FAULT,
} DosHaltKind;

typedef struct {
    DosHaltKind kind;
    int exit_code;
    bool interrupted;       /* DOS_HALT_NEED_INPUT: because of a stop request */
    bool rewind;            /* DOS_HALT_FAULT: CS:IP goes back to the instruction */
    const char *fault_kind;
    char message[DOS_STOP_MESSAGE_CAPACITY];
} DosHalt;

typedef struct {
    uint8_t memory[DOS_MEMORY_SIZE];
    DosCpu cpu;
    DosDevices devices;
    DosPalette palette;
    Arena arena;                    /* program output and paths */
    Str cwd;                        /* the program's current folder on the host */
    bool timer;                     /* deliver IRQ0 (off in tests, for repeatable runs) */
    bool blocking_input;            /* wait for keys instead of stopping with DOS_STOP_INPUT */
    DosMachineEvents events;

    /* The program. */
    bool exited;
    int exit_code;
    char exit_note[DOS_STOP_MESSAGE_CAPACITY];
    uint32_t program_size;
    bool is_exe;
    uint16_t load_segment;
    uint16_t stack_top_segment;     /* top of the program's stack, for the backtrace */
    uint32_t stack_top_offset;
    StrBuilder output;              /* everything written through DOS and BIOS, in CP437 */

    /* Native interrupt handling. */
    bool in_stub;                   /* running a handler reached through its stub */
    int16_t chain;                  /* interrupt to raise after the handler, or -1 */
    DosHalt halt;

    /* Keyboard. The queues are shared with the threads that feed keys, under `lock`. */
    Mutex lock;
    Condition key_arrived;
    DosKey keys[DOS_KEY_QUEUE_CAPACITY];
    int key_first;
    int key_count;
    uint8_t hw_keys[DOS_HW_KEY_QUEUE_CAPACITY];     /* make/break bytes waiting for IRQ1 */
    int hw_key_first;
    int hw_key_count;
    atomic_bool stop_requested;
    atomic_bool waiting_input;

    /* DOS console input. */
    int16_t pending_scan;           /* scan code of an extended key, for the next read; -1 */
    bool line_active;               /* a line is being typed (resumable after a stop) */
    uint8_t line_length;
    uint8_t line[DOS_LINE_CAPACITY];
    uint8_t stdin_length;           /* typed bytes not yet read through handle 0 */
    uint8_t stdin_buffer[DOS_STDIN_CAPACITY];

    /* DOS files and memory. */
    bool file_open[DOS_MAX_FILES];
    FileHandle files[DOS_MAX_FILES];
    uint16_t dta_segment;
    uint16_t dta_offset;
    int block_count;
    DosMemoryBlock blocks[DOS_MAX_BLOCKS];

    /* Virtual clock and speed. */
    int speed;                      /* % of DOS_REFERENCE_IPS; 0 = as fast as possible */
    double clock_base;              /* virtual seconds when the clock last stopped */
    double wall_start;              /* host seconds when it started running; < 0: stopped */
    double ips_wall;
    uint64_t ips_count;
    int speaker_frequency;

    /* The 8x8 font, for text in mode 13h. */
    bool has_font8x8;
    uint8_t font8x8[256 * 8];

    /* Debugging. */
    uint8_t breakpoint_bits[DOS_MEMORY_SIZE / 8];
    int breakpoint_count;
    uint8_t watched_bits[DOS_MEMORY_SIZE / 8];
    int watch_count;
    DosWatch watches[DOS_MAX_WATCHES];
    bool has_read_watches;
    bool has_write_watches;
    bool has_watch_hit;
    DosWatchHit watch_hit;
    int int_break_count;
    DosIntBreak int_breaks[DOS_MAX_INT_BREAKS];
    bool has_int_hit;
    DosIntBreak int_hit;
    bool history_enabled;
    DosHistory history;
    bool journaling;                /* records go to the newest history entry */
    char undo_refusal[256];         /* why the last undo could not happen */
    bool soft_state_noted;          /* in the newest entry */
    bool palette_noted;
    DosFlow *flow;                  /* the TimeFlow recording (from the arena); nullptr if
                                       none was started */
} DosMachine;

/* ------------------------------------------------------------------ life and loading */

/* A powered-on machine with no program. `cwd` is the folder DOS paths are relative to.
   The machine is large (over 1 MiB): give it static or arena storage, not the stack. */
void dos_machine_init(DosMachine *machine, Str cwd, bool timer, bool blocking_input);

/* Closes the program's files and releases the history and output. */
void dos_machine_free(DosMachine *machine);

[[nodiscard]] bool dos_machine_load_com(DosMachine *machine, const uint8_t *data, size_t length,
                                        Str args, Str name, Error *error);
[[nodiscard]] bool dos_machine_load_exe(DosMachine *machine, const uint8_t *data, size_t length,
                                        Str args, Str name, Error *error);

/* .COM or .EXE: the MZ signature decides, as on DOS, not the extension. */
[[nodiscard]] bool dos_machine_load_program_file(DosMachine *machine, Str path, Str args,
                                                 Error *error);

/* ------------------------------------------------------------------ running */

/* Executes from CS:IP. With `skip_breakpoint`, a breakpoint at the starting CS:IP does not
   stop it. `limit` 0 means no limit; `until` may have a nullptr function. */
DosRunStop dos_machine_run(DosMachine *machine, uint64_t limit, bool skip_breakpoint,
                           DosRunUntil until);

/* Asks a run in progress to stop, from any thread. */
void dos_machine_interrupt(DosMachine *machine);

/* Speed in % of the reference 8086 (1..1000), or 0 for the emulator's fastest. It takes
   effect at once, also while the machine runs. */
[[nodiscard]] bool dos_machine_set_speed(DosMachine *machine, int percent, Error *error);

/* Seconds on the program's clock (stopped outside runs, slower below 100%). */
double dos_machine_virtual_time(const DosMachine *machine);

/* ------------------------------------------------------------------ keyboard */

/* A key for the BIOS buffer (INT 16h, INT 21h). `scan` -1 looks it up from the character. */
void dos_machine_feed_key(DosMachine *machine, uint8_t ascii, int scan);

/* A hardware key (make or break, E0h-prefixed if extended), for port 60h and IRQ1. The
   BIOS buffer is fed by text (dos_machine_feed_key), so this does not duplicate keys. */
void dos_machine_key_event(DosMachine *machine, uint8_t scan, bool down, bool extended);

/* Each character of `text` (UTF-8) as a key; '\n' is Enter. */
void dos_machine_feed_text(DosMachine *machine, Str text);

/* A named key ("up", "f1", "enter"...) as (ascii, scan). */
[[nodiscard]] bool dos_machine_special_key(Str name, uint8_t *ascii, uint8_t *scan);

/* ------------------------------------------------------------------ debugging */

void dos_machine_set_breakpoint(DosMachine *machine, uint32_t linear, bool enabled);
bool dos_machine_has_breakpoint(const DosMachine *machine, uint32_t linear);
void dos_machine_clear_breakpoints(DosMachine *machine);

/* Replaces the watchpoints; a later watch takes the bytes it shares with an earlier one. */
void dos_machine_set_watches(DosMachine *machine, const DosWatch *watches, int count);

/* The id of the watch that owns byte `linear`, or -1. */
int dos_machine_watch_at(const DosMachine *machine, uint32_t linear, DosWatchKind *kind);

void dos_machine_set_int_breaks(DosMachine *machine, const DosIntBreak *breaks, int count);

/* Turns the history of the last `capacity` instructions on (0 turns it off). */
void dos_machine_enable_history(DosMachine *machine, size_t capacity);

/* Undoes the last instruction in the history. Returns nullptr if it did, or why it could
   not (text owned by the machine, valid until the next call). */
const char *dos_machine_undo(DosMachine *machine);

/* Instructions in the history. */
size_t dos_machine_history_count(const DosMachine *machine);

/* CS:IP of the instruction `index_from_end` (1 = the last one executed). */
[[nodiscard]] bool dos_machine_history_at(const DosMachine *machine, size_t index_from_end,
                                          uint16_t *cs, uint16_t *ip);

/* The write watch hit by the last instruction's memory writes, or -1. */
int dos_machine_watch_written_by_last(const DosMachine *machine);

/* Starts a TimeFlow recording from the present (dos/flow.h), replacing an earlier one.
   `journal_size` 0 = DOS_FLOW_DEFAULT_JOURNAL. Going back in time ends the recording, since
   the program would then live a different future. */
void dos_machine_start_flow(DosMachine *machine, size_t journal_size);

/* Ends the recording; it stays readable through dos_machine_flow. */
void dos_machine_stop_flow(DosMachine *machine);

bool dos_machine_is_recording_flow(const DosMachine *machine);

/* The recording, up to date with the stopped machine, or nullptr if none was started. */
const TfRecording *dos_machine_flow(DosMachine *machine);

/* ------------------------------------------------------------------ state */

uint32_t dos_machine_pc(const DosMachine *machine);

/* Copies up to `size` bytes from `linear` (fewer at the end of memory). Returns the count. */
size_t dos_machine_read(const DosMachine *machine, uint32_t linear, void *buffer, size_t size);

/* Writes memory from outside the program; the history no longer applies and is cleared. */
void dos_machine_write(DosMachine *machine, uint32_t linear, const void *data, size_t size);

uint8_t dos_machine_video_mode(const DosMachine *machine);
int dos_machine_columns(const DosMachine *machine);
int dos_machine_rows(const DosMachine *machine);
void dos_machine_cursor(const DosMachine *machine, int *row, int *column);

/* Row `row` of the text screen in UTF-8, trailing blanks removed; empty in graphics modes. */
Str dos_machine_screen_line(const DosMachine *machine, Arena *arena, int row);

/* Everything the program wrote, in UTF-8. */
Str dos_machine_output_text(const DosMachine *machine, Arena *arena);

int dos_machine_speaker_frequency(const DosMachine *machine);

/* The DOS error text for a code ("arquivo nao encontrado"...), or nullptr. */
const char *dos_machine_error_text(int code);

/* ------------------------------------------------------------------ for the handlers */
/*
 * Services for the native interrupt handlers in dos/bios.c and dos/kernel.c. A handler
 * that cannot finish records why in machine->halt through one of the halt functions and
 * returns false; the false travels up to dos_machine_run.
 */

/* Writes a byte as the program would: the history can undo it and watchpoints see it. */
void dos_machine_poke(DosMachine *machine, uint32_t linear, uint8_t value);
void dos_machine_poke_block(DosMachine *machine, uint32_t linear, const uint8_t *data,
                            size_t size);
void dos_machine_fill(DosMachine *machine, uint32_t linear, uint8_t value, size_t size);

/* The BIOS data area at 0040:offset. */
uint8_t dos_machine_bda(const DosMachine *machine, uint16_t offset);
void dos_machine_set_bda(DosMachine *machine, uint16_t offset, uint8_t value);
void dos_machine_set_bda16(DosMachine *machine, uint16_t offset, uint16_t value);

/* Saves the state outside memory (devices, keyboard, DOS) in the history, once per
   instruction, before a handler changes it. */
void dos_machine_note_soft_state(DosMachine *machine);

/* The same for the palette, before it changes. */
void dos_machine_note_palette(DosMachine *machine);

/* Records the instruction as one that cannot be undone (it touched the disk). */
void dos_machine_note_barrier(DosMachine *machine, const char *what);

/* A port read as the CPU would do it (the history saves the device state first). */
uint16_t dos_machine_port_in(DosMachine *machine, uint16_t port, bool is_word);

/* Appends a character to the program output and reports it. */
void dos_machine_emit(DosMachine *machine, uint8_t c);

/* Takes the next key from the BIOS buffer (or only looks at it, without `remove`), waiting
   if blocking input is on. False if execution must stop instead. */
[[nodiscard]] bool dos_machine_take_key(DosMachine *machine, bool remove, DosKey *key);

/* Whether a key is in the BIOS buffer. */
bool dos_machine_has_key(DosMachine *machine);
bool dos_machine_peek_key(DosMachine *machine, DosKey *key);

/* Empties the BIOS buffer. */
void dos_machine_flush_keys(DosMachine *machine);

/* Waits `microseconds` on the program's clock; a stop request cuts it short. */
void dos_machine_wait(DosMachine *machine, uint64_t microseconds);

void dos_machine_halt_exit(DosMachine *machine, int code, const char *note);
void dos_machine_halt_trap(DosMachine *machine);

[[gnu::format(gnu_printf, 4, 5)]]
void dos_machine_halt_fault(DosMachine *machine, const char *kind, bool rewind,
                            const char *format, ...);
