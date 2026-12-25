/*
 * timeflow/x64_layout.h — the memory an instrumented x86-64 program shares with asmdbg while
 * it records (phase FX3a), and the records it writes there.
 *
 * Two sides include this file: asmdbg (timeflow/x64_ring.c reads the memory) and the runtime
 * that goes into the program (timeflow/target/tf_runtime.c, compiled by the program's build
 * in build-timeflow/), so it is plain C that both compilers accept, with no asmdbg headers.
 *
 * The program creates a named file mapping ("Local\asmdbg-timeflow-<pid>" unless the
 * environment variable ASMDBG_TF_NAME names another) laid out as
 *
 *     [header, TFX_HEADER_BYTES][base snapshot, page-rounded][chunk 0][guard]...[chunk n-1][guard]
 *
 * The base snapshot is the program image's writable memory (from the first writable section
 * to the end of the last one) as it was when the recording started, and is kept valid at
 * base_tick: before a chunk is written again, the writes it held are applied to the snapshot.
 *
 * The chunks hold the records, in the order the program ran. Each chunk is followed by a
 * page with no access: the record that crosses into it faults, and the runtime's exception
 * handler moves the record to the start of the next chunk and lets the instruction go on.
 * So the instrumentation never compares (it must not change the flags) and still never
 * writes past a chunk.
 *
 * Records (little-endian, every record a multiple of 4 bytes):
 *
 *     block  u32 RVA of the first instruction of a basic block that starts running
 *            (always < 0x80000000)
 *     write  u32 TFX_WRITE | size, u64 address, then the size new bytes, padded to 4
 *            (at least 4): written after the instruction that stored them
 *     fill   u32 TFX_FILL | element size, u64 rdi, u64 rcx, u64 rax: written before a
 *            `rep stos` (or a `stos`, count 1): count elements of the low bytes of rax
 *
 * The instruction a write belongs to is not in the record: the n-th write after a block
 * record belongs to the n-th instruction of that block that records writes (a block runs
 * straight through), which the program's .tfmap section lists (see below).
 *
 * The .tfmap section of the program (one part per instrumented object, each 4-aligned):
 *
 *     u32 TFX_MAP_MAGIC, u32 bytes of the part, u32 files, u32 instructions, u32 RVA of the
 *     runtime's __tf_frame (the reference makes the link fail when the runtime is missing)
 *     per file: u32 length, the path bytes, padded to 4
 *     per instruction: u32 RVA, u32 file, i32 line, u32 TfxInstructionFlag bits
 */
#ifndef ASMDBG_TIMEFLOW_X64_LAYOUT_H
#define ASMDBG_TIMEFLOW_X64_LAYOUT_H

#include <stdint.h>

#define TFX_MAGIC 0x5846544742444D41ull     /* "AMDBGTFX" */
#define TFX_VERSION 2u
#define TFX_HEADER_BYTES 65536u
#define TFX_GUARD_BYTES 4096u
#define TFX_MAX_CHUNKS 1024u
#define TFX_MOMENTS 64u
#define TFX_MAP_MAGIC 0x314D4654u           /* "TFM1" */

/* The first u32 of a record: below TFX_WRITE it is a block. */
#define TFX_WRITE 0x80000000u
#define TFX_FILL 0x90000000u
#define TFX_KIND_MASK 0xF0000000u
#define TFX_SIZE_MASK 0x0000FFFFu

/* Thread-local slots of the TEB (TlsSlots, gs:[0x1480 + 8 * slot]) the instrumentation uses:
   the record pointer and two saved registers. The runtime takes them with TlsAlloc before
   any instrumented code runs. */
#define TFX_SLOT_POINTER 60
#define TFX_SLOT_SAVE_A 61
#define TFX_SLOT_SAVE_B 62
#define TFX_SLOT_DISCARD 63
#define TFX_TEB_SLOTS 0x1480

enum {
    TFX_INSTRUCTION_BLOCK = 1,      /* starts a basic block (a block record names it) */
    TFX_INSTRUCTION_WRITE = 2,      /* a write record follows it */
    TFX_INSTRUCTION_FILL = 4,       /* a fill record comes before it */
    TFX_INSTRUCTION_UNSEEN = 8,     /* writes memory the journal does not see (string copy,
                                       atomic, segment override, too wide) */
    TFX_INSTRUCTION_STACK = 16,     /* writes the stack (not journaled) */
    TFX_INSTRUCTION_FRAME = 32,     /* the frame marker: the runtime counts a frame before it */
    TFX_INSTRUCTION_JUMP = 64,      /* a jump (jmp, jcc, loop): its block ends with it */
};

typedef struct {
    uint64_t sequence;              /* order in which chunks were started (0 = unused) */
    uint64_t used;                  /* bytes of records (the current chunk: see position) */
    uint64_t frames;                /* frames counted when it started */
    uint64_t ticks;                 /* instructions run before its first record */
} TfxChunk;

/* When the last frames reached some point (QueryPerformanceCounter). Entry n (from 0) is at
   n % TFX_MOMENTS and is written before `count` goes past it; the last one's time moves
   forward while its frame goes on. */
typedef struct {
    volatile uint64_t count;
    volatile uint64_t frame[TFX_MOMENTS];
    volatile uint64_t time[TFX_MOMENTS];
} TfxMoments;

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t error;                 /* TfxError: why the recording could not start */
    uint64_t view;                  /* where the program sees this memory */
    uint64_t image_base;            /* where the program's executable is loaded */
    uint64_t base_address;          /* the snapshot covers [base_address, + base_size) */
    uint64_t base_size;
    uint64_t base_offset;           /* of the snapshot in this memory */
    uint64_t base_tick;             /* the tick the snapshot is valid at */
    uint64_t chunk_offset;          /* of chunk 0 */
    uint64_t chunk_size;            /* bytes of a chunk, without its guard page */
    uint32_t chunk_count;
    uint32_t main_thread;           /* the only thread recorded */
    uint32_t process_id;
    volatile uint32_t pause_request;    /* asmdbg sets it; the program stops at the next frame */
    volatile uint32_t paused;           /* the program is waiting at the frame marker */
    volatile uint32_t exited;           /* the program ended normally */
    volatile uint64_t frames;           /* passes through the frame marker */
    volatile uint64_t position;         /* program address of the next record (exact while
                                           paused or after the end) */
    volatile uint64_t sequence;         /* sequence of the current chunk */
    volatile uint64_t current;          /* index of the current chunk */
    volatile uint64_t lost;             /* records of other threads (not kept) */
    volatile uint32_t attached;         /* asmdbg opened this memory: with ASMDBG_TF_HOLD set,
                                           the program does not end before that (a short
                                           program would take its recording with it) */
    volatile uint32_t switching;        /* the runtime is moving to the next chunk: the
                                           header and the base are being changed (a reader
                                           that stopped the thread from outside waits) */
    uint64_t own_address;           /* the runtime's own variables, in the program's writable */
    uint64_t own_size;              /* memory: only it writes them (phase FX4b2) */
    uint64_t reserved[5];
    TfxChunk chunks[TFX_MAX_CHUNKS];
    /* A captured image of the window arrives some milliseconds after it was painted; these
       tell which frame was already painted by then (phase FX6b). */
    TfxMoments began;               /* the frame marker was reached */
    TfxMoments painted;             /* a call that shows or paints returned (none: the
                                       program has no such call the instrumenter knows) */
} TfxHeader;

enum {
    TFX_ERROR_NONE = 0,
    TFX_ERROR_SLOTS = 1,            /* the TLS slots 60-63 were taken */
    TFX_ERROR_MEMORY = 2,           /* the shared memory could not be made */
};

#endif
