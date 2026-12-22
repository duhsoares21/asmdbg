/*
 * dos/flow.h — the TimeFlow recording of the DOS machine: feeds a timeflow recording
 * (timeflow/recording.h) from the run loop, one instruction and one written byte at a time.
 *
 * The machine (dos/machine.c) calls in at four points: before an instruction runs, after it
 * finished, when it was cut short and will run again (a key is missing, a fault puts CS:IP
 * back), and before every byte written. Written bytes are only noted as ranges while the
 * instruction runs; their NEW values are read from memory once it finished, so a byte the
 * instruction writes twice is recorded with its final value. Writes made between two
 * instructions (an interrupt pushing the return address) belong to the instruction before,
 * as the system's; writes made by a BIOS or DOS function belong to the INT that called it,
 * also as the system's.
 *
 * Runs: an instruction continues the open run when it starts where the previous one ended
 * (CS:IP + its length) in the same CS; any jump, call, interrupt or native handler opens a
 * new one. So the instructions of a run can be found again by decoding from its start.
 *
 * The whole 1 MiB is the recorded memory, the video memory included, and right after it the
 * VGA palette (256 colours x red, green, blue, 6-bit components; DosPalette) at
 * DOS_FLOW_PALETTE: everything the screen is drawn from is in the recording, so the screen
 * of any tick can be rebuilt. The palette changes rarely and a whole palette is large, so
 * the machine only says that it may change (dos_flow_note_palette) and the flow records the
 * bytes that did change when the instruction finished, against its own copy.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/vec.h"
#include "dos/cpu.h"
#include "timeflow/compare.h"
#include "timeflow/recording.h"

constexpr int DOS_FLOW_PENDING_CAPACITY = 256;
constexpr size_t DOS_FLOW_DEFAULT_JOURNAL = 64u << 20;
constexpr size_t DOS_FLOW_MAX_JOURNAL = 1024u << 20;
constexpr uint32_t DOS_FLOW_PALETTE = DOS_MEMORY_SIZE;
constexpr size_t DOS_FLOW_PALETTE_SIZE = 256 * 3;
constexpr size_t DOS_FLOW_MEMORY_SIZE = DOS_MEMORY_SIZE + DOS_FLOW_PALETTE_SIZE;

/* A range written while an instruction runs (or between two), not yet in the recording. */
typedef struct {
    uint32_t address;
    uint32_t size;
    uint64_t tick;
    uint32_t at;
    TfOrigin origin;
    bool before_start;      /* made before the first instruction: goes into the base */
} DosFlowWrite;

typedef struct {
    TfRecording recording;
    const uint8_t *memory;          /* the machine's 1 MiB */
    const uint8_t *palette;         /* its DOS_FLOW_PALETTE_SIZE bytes of palette */
    uint8_t recorded_palette[DOS_FLOW_PALETTE_SIZE];   /* the palette as last recorded */
    bool is_palette_noted;          /* it may have changed since */
    DosFlowWrite palette_change;    /* who would have changed it (address and size unused) */
    bool is_recording;              /* false once stopped: kept for questions */
    bool in_instruction;
    uint16_t instruction_cs;
    uint16_t instruction_ip;
    uint32_t instruction_address;
    bool instruction_is_stub;       /* a native handler reached through its stub */
    bool has_previous;
    uint32_t previous_address;      /* of the last instruction finished */
    bool has_expected;
    uint32_t expected;              /* where the next instruction continues the run */
    int pending_count;
    DosFlowWrite pending[DOS_FLOW_PENDING_CAPACITY];
} DosFlow;

/* Starts recording from the current state of `memory` (DOS_MEMORY_SIZE bytes) and
   `palette` (DOS_FLOW_PALETTE_SIZE bytes), with a journal of about `journal_size` bytes
   (0 = DOS_FLOW_DEFAULT_JOURNAL; at most DOS_FLOW_MAX_JOURNAL). A flow that was recording
   before is replaced. */
void dos_flow_start(DosFlow *flow, const uint8_t *memory, const uint8_t *palette,
                    size_t journal_size);
void dos_flow_free(DosFlow *flow);

/* Ends the recording; what was recorded stays for questions. */
void dos_flow_stop(DosFlow *flow);

/* Puts the writes made since the last instruction into the recording, so it shows the
   machine's present. Call before asking it anything while the machine is stopped. */
void dos_flow_sync(DosFlow *flow);

void dos_flow_begin_instruction(DosFlow *flow, uint16_t cs, uint16_t ip, bool is_stub);

/* The instruction finished; `length` is how many bytes it had (DosCpu.fetched). */
void dos_flow_end_instruction(DosFlow *flow, uint8_t length);

/* The instruction did not happen: its writes were undone and it will run again. */
void dos_flow_cancel_instruction(DosFlow *flow);

/* Before `size` bytes at `linear` are written by the CPU (`by_program`) or by a native
   handler. */
void dos_flow_note_write(DosFlow *flow, uint32_t linear, size_t size, bool by_program);

/* Before the palette may change: by the program (an OUT to the DAC) or by the BIOS. */
void dos_flow_note_palette(DosFlow *flow, bool by_program);

/* After the debugger wrote `size` bytes at `linear` from outside the program. */
void dos_flow_debugger_write(DosFlow *flow, uint32_t linear, size_t size);

/* TfIndexInRun for DOS recordings (`context` is the TfRecording): decodes the run from its
   start in the recorded memory. */
int64_t dos_flow_index_in_run(void *context, const TfRun *run, uint64_t address);

/* Whether the run's last instruction is a jump (JMP, a conditional jump, LOOP/JCXZ): not a
   call, return or interrupt. */
bool dos_flow_run_ends_in_jump(const TfRecording *recording, const TfRun *run);

/* TfRunDecode for DOS recordings (`context` is the TfRecording): each instruction of the
   run (TfInstruction, from `arena`), ending a block after a conditional jump or LOOP that
   was not taken (taken ones end the run). */
void dos_flow_run_instructions(void *context, const TfRun *run, Arena *arena,
                               Vec *instructions);

/* The linear address of each instruction of the run, in order, into `addresses` (uint32_t,
   from `arena`). */
void dos_flow_run_addresses(const TfRecording *recording, const TfRun *run, Arena *arena,
                            Vec *addresses);
