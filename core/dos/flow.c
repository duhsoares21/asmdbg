/*
 * dos/flow.c — the DOS machine's side of a TimeFlow recording. See dos/flow.h.
 */
#include "dos/flow.h"

#include <string.h>

#include "dos/cpu.h"
#include "dos/disasm.h"

void dos_flow_start(DosFlow *flow, const uint8_t *memory, const uint8_t *palette,
                    size_t journal_size) {
    if (flow->recording.journal != nullptr) {
        tf_recording_free(&flow->recording);
    }
    memset(flow, 0, sizeof *flow);
    size_t size = journal_size == 0 ? DOS_FLOW_DEFAULT_JOURNAL : journal_size;
    size = size < DOS_FLOW_MAX_JOURNAL ? size : DOS_FLOW_MAX_JOURNAL;
    tf_recording_init(&flow->recording, 0, nullptr, DOS_FLOW_MEMORY_SIZE, size);
    tf_recording_patch_base(&flow->recording, 0, memory, DOS_MEMORY_SIZE);
    tf_recording_patch_base(&flow->recording, DOS_FLOW_PALETTE, palette, DOS_FLOW_PALETTE_SIZE);
    memcpy(flow->recorded_palette, palette, DOS_FLOW_PALETTE_SIZE);
    flow->memory = memory;
    flow->palette = palette;
    flow->is_recording = true;
}

void dos_flow_free(DosFlow *flow) {
    if (flow->recording.journal != nullptr) {
        tf_recording_free(&flow->recording);
    }
    flow->is_recording = false;
}

/* ------------------------------------------------------------------ writes */

/* The palette bytes that differ from the last recorded ones, as one write per changed
   stretch. */
static void flush_palette(DosFlow *flow) {
    const DosFlowWrite *change = &flow->palette_change;
    size_t i = 0;
    while (i < DOS_FLOW_PALETTE_SIZE) {
        if (flow->palette[i] == flow->recorded_palette[i]) {
            i += 1;
            continue;
        }
        size_t end = i;
        while (end < DOS_FLOW_PALETTE_SIZE && flow->palette[end] != flow->recorded_palette[end]) {
            end += 1;
        }
        uint32_t address = DOS_FLOW_PALETTE + (uint32_t)i;
        if (change->before_start) {
            tf_recording_patch_base(&flow->recording, address, flow->palette + i, end - i);
        } else {
            tf_recording_add_write(&flow->recording, change->tick, change->at, address,
                                   change->origin, flow->palette + i, end - i);
        }
        memcpy(flow->recorded_palette + i, flow->palette + i, end - i);
        i = end;
    }
    flow->is_palette_noted = false;
}

static void flush_pending(DosFlow *flow) {
    if (flow->is_palette_noted) {
        flush_palette(flow);
    }
    for (int i = 0; i < flow->pending_count; i++) {
        const DosFlowWrite *write = &flow->pending[i];
        uint32_t available = DOS_MEMORY_SIZE - write->address;
        size_t size = write->size < available ? write->size : available;
        const uint8_t *bytes = flow->memory + write->address;
        if (write->before_start) {
            tf_recording_patch_base(&flow->recording, write->address, bytes, size);
        } else {
            tf_recording_add_write(&flow->recording, write->tick, write->at, write->address,
                                   write->origin, bytes, size);
        }
    }
    flow->pending_count = 0;
}

void dos_flow_sync(DosFlow *flow) {
    if (flow->is_recording && !flow->in_instruction) {
        flush_pending(flow);
    }
}

/* Who a write made now belongs to: the instruction running, else the one before it, else
   nobody yet (it goes into the base). */
static DosFlowWrite write_now(const DosFlow *flow, TfOrigin origin) {
    DosFlowWrite write = { .origin = origin };
    const TfRecording *recording = &flow->recording;
    if (flow->in_instruction) {
        write.tick = recording->now_tick;
        write.at = flow->instruction_address;
    } else if (recording->now_tick > 0) {
        write.tick = recording->now_tick - 1;
        write.at = flow->previous_address;
    } else {
        write.before_start = true;
    }
    return write;
}

static void note_range(DosFlow *flow, uint32_t linear, size_t size, TfOrigin origin) {
    linear &= DOS_MEMORY_SIZE - 1;
    DosFlowWrite write = write_now(flow, origin);
    write.address = linear;
    write.size = (uint32_t)size;

    /* Bytes next to the last range of the same instruction and origin extend it. */
    if (flow->pending_count > 0) {
        DosFlowWrite *last = &flow->pending[flow->pending_count - 1];
        bool same = last->tick == write.tick && last->origin == write.origin
                    && last->before_start == write.before_start;
        if (same && last->address + last->size == linear) {
            last->size += write.size;
            return;
        }
        if (same && linear >= last->address && linear + size <= last->address + last->size) {
            return;
        }
        if (flow->pending_count == DOS_FLOW_PENDING_CAPACITY) {
            /* Out of room: widen the last range over the new one. Bytes in between are
               recorded with their (unchanged) value, which keeps every value right. */
            uint32_t start = last->address < linear ? last->address : linear;
            uint32_t end = last->address + last->size > linear + size
                               ? last->address + last->size : linear + (uint32_t)size;
            last->address = start;
            last->size = end - start;
            return;
        }
    }
    flow->pending[flow->pending_count++] = write;
}

void dos_flow_note_write(DosFlow *flow, uint32_t linear, size_t size, bool by_program) {
    if (!flow->is_recording) {
        return;
    }
    bool is_program = by_program && flow->in_instruction && !flow->instruction_is_stub;
    note_range(flow, linear, size, is_program ? TF_ORIGIN_PROGRAM : TF_ORIGIN_SYSTEM);
}

void dos_flow_note_palette(DosFlow *flow, bool by_program) {
    if (!flow->is_recording || flow->is_palette_noted) {
        return;
    }
    bool is_program = by_program && flow->in_instruction && !flow->instruction_is_stub;
    flow->palette_change = write_now(flow, is_program ? TF_ORIGIN_PROGRAM : TF_ORIGIN_SYSTEM);
    flow->is_palette_noted = true;
}

void dos_flow_debugger_write(DosFlow *flow, uint32_t linear, size_t size) {
    if (!flow->is_recording) {
        return;
    }
    note_range(flow, linear, size, TF_ORIGIN_DEBUGGER);
    flush_pending(flow);
}

/* ------------------------------------------------------------------ instructions */

void dos_flow_begin_instruction(DosFlow *flow, uint16_t cs, uint16_t ip, bool is_stub) {
    flush_pending(flow);
    flow->in_instruction = true;
    flow->instruction_cs = cs;
    flow->instruction_ip = ip;
    flow->instruction_address = dos_cpu_linear(cs, ip);
    flow->instruction_is_stub = is_stub;
}

void dos_flow_end_instruction(DosFlow *flow, uint8_t length) {
    if (!flow->in_instruction) {
        return;
    }
    flush_pending(flow);
    bool continues = flow->has_expected && flow->expected == flow->instruction_address
                     && !flow->instruction_is_stub;
    tf_recording_instruction(&flow->recording, flow->instruction_cs, flow->instruction_address,
                             continues);
    flow->has_expected = !flow->instruction_is_stub;
    flow->expected = dos_cpu_linear(flow->instruction_cs,
                                    (uint16_t)(flow->instruction_ip + length));
    flow->has_previous = true;
    flow->previous_address = flow->instruction_address;
    flow->in_instruction = false;
}

void dos_flow_cancel_instruction(DosFlow *flow) {
    if (flow->in_instruction) {
        flow->pending_count = 0;
        flow->is_palette_noted = false;
        flow->in_instruction = false;
    }
}

void dos_flow_stop(DosFlow *flow) {
    if (!flow->is_recording) {
        return;
    }
    dos_flow_cancel_instruction(flow);
    flush_pending(flow);
    tf_recording_close_run(&flow->recording);
    flow->is_recording = false;
}

/* ------------------------------------------------------------------ decoding runs */

/* Decodes up to the run's `count` instructions; calls `visit` for each until it says stop. */
static void walk_run(const TfRecording *recording, const TfRun *run,
                     bool (*visit)(void *context, uint32_t index, uint32_t address),
                     void *context) {
    uint16_t segment = (uint16_t)run->segment;
    uint16_t offset = (uint16_t)(run->start - ((uint64_t)segment << 4));
    for (uint32_t i = 0; i < run->count; i++) {
        uint32_t address = dos_cpu_linear(segment, offset);
        if (!visit(context, i, address) || address == run->last) {
            return;
        }
        DosInstruction instruction;
        dos_disasm_decode(recording->base, segment, offset, &instruction);
        offset = (uint16_t)(offset + instruction.length);
    }
}

typedef struct {
    uint32_t target;
    int64_t index;
} IndexSearch;

static bool find_index(void *context, uint32_t index, uint32_t address) {
    IndexSearch *search = context;
    if (address == search->target) {
        search->index = index;
        return false;
    }
    return true;
}

int64_t dos_flow_index_in_run(void *context, const TfRun *run, uint64_t address) {
    if (run->segment >= 0x10000 || run->start != (uint64_t)(uint32_t)run->start) {
        return -1;
    }
    IndexSearch search = { .target = (uint32_t)address, .index = -1 };
    walk_run(context, run, find_index, &search);
    return search.index;
}

bool dos_flow_run_ends_in_jump(const TfRecording *recording, const TfRun *run) {
    uint16_t segment = (uint16_t)run->segment;
    if (run->segment >= 0x10000 || run->last < ((uint64_t)segment << 4)) {
        return false;
    }
    uint16_t offset = (uint16_t)(run->last - ((uint64_t)segment << 4));
    DosInstruction instruction;
    dos_disasm_decode(recording->base, segment, offset, &instruction);
    return instruction.kind == DOS_INSTRUCTION_JMP || instruction.kind == DOS_INSTRUCTION_JCC
           || instruction.kind == DOS_INSTRUCTION_LOOP;
}

void dos_flow_run_instructions(void *context, const TfRun *run, Arena *arena,
                               Vec *instructions) {
    const TfRecording *recording = context;
    vec_init(instructions, arena, sizeof(TfInstruction));
    if (run->segment >= 0x10000) {
        return;
    }
    uint16_t segment = (uint16_t)run->segment;
    uint16_t offset = (uint16_t)(run->start - ((uint64_t)segment << 4));
    for (uint32_t i = 0; i < run->count; i++) {
        uint32_t address = dos_cpu_linear(segment, offset);
        DosInstruction instruction;
        dos_disasm_decode(recording->base, segment, offset, &instruction);
        TfInstruction *item = vec_push(instructions);
        item->address = address;
        item->ends_block = instruction.kind == DOS_INSTRUCTION_JCC
                           || instruction.kind == DOS_INSTRUCTION_LOOP;
        if (address == run->last) {
            return;
        }
        offset = (uint16_t)(offset + instruction.length);
    }
}

static bool collect_address(void *context, [[maybe_unused]] uint32_t index, uint32_t address) {
    *(uint32_t *)vec_push(context) = address;
    return true;
}

void dos_flow_run_addresses(const TfRecording *recording, const TfRun *run, Arena *arena,
                            Vec *addresses) {
    vec_init(addresses, arena, sizeof(uint32_t));
    walk_run(recording, run, collect_address, addresses);
}
