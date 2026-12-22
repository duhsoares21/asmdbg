/*
 * timeflow/recording.c — the circular journal of runs and writes, and the base that
 * absorbs the writes the journal drops.
 *
 * Journal positions grow forever (64 bits do not run out); the byte at position p lives at
 * journal[p % journal_size]. Payloads are little-endian fields packed by hand:
 *
 *     run    tick 8, count 4, segment 4, start 8, last 8
 *     write  tick 8, at 8, address 8, origin 1, then the new bytes
 */
#include "timeflow/recording.h"

#include <string.h>

constexpr size_t RECORD_OVERHEAD = 1 + 4 + 4;
constexpr size_t RUN_PAYLOAD = 8 + 4 + 4 + 8 + 8;
constexpr size_t WRITE_HEADER = 8 + 8 + 8 + 1;

void tf_recording_init(TfRecording *recording, uint64_t memory_start, const uint8_t *memory,
                       size_t memory_size, size_t journal_size) {
    size_t size = TF_JOURNAL_MIN;
    while (size < journal_size) {
        size *= 2;
    }
    memset(recording, 0, sizeof *recording);
    arena_init(&recording->arena, 64 * 1024);
    recording->memory_start = memory_start;
    recording->memory_size = memory_size;
    recording->base = arena_alloc(&recording->arena, memory_size);
    if (memory != nullptr) {
        memcpy(recording->base, memory, memory_size);
    }
    recording->journal = arena_alloc(&recording->arena, size);
    recording->journal_size = size;
}

void tf_recording_free(TfRecording *recording) {
    arena_free(&recording->arena);
    memset(recording, 0, sizeof *recording);
}

size_t tf_recording_used(const TfRecording *recording) {
    return (size_t)(recording->end - recording->first);
}

/* ------------------------------------------------------------------ journal bytes */

static void put_bytes(TfRecording *recording, uint64_t position, const void *bytes, size_t size) {
    if (size == 0) {
        return;
    }
    size_t at = (size_t)(position % recording->journal_size);
    size_t first_part = recording->journal_size - at < size ? recording->journal_size - at : size;
    memcpy(recording->journal + at, bytes, first_part);
    memcpy(recording->journal, (const uint8_t *)bytes + first_part, size - first_part);
}

void tf_recording_read(const TfRecording *recording, uint64_t position, void *buffer,
                       size_t size) {
    if (size == 0) {
        return;
    }
    size_t at = (size_t)(position % recording->journal_size);
    size_t first_part = recording->journal_size - at < size ? recording->journal_size - at : size;
    memcpy(buffer, recording->journal + at, first_part);
    memcpy((uint8_t *)buffer + first_part, recording->journal, size - first_part);
}

static uint64_t read_u64(const TfRecording *recording, uint64_t position) {
    uint8_t bytes[8];
    tf_recording_read(recording, position, bytes, 8);
    uint64_t value = 0;
    for (int i = 7; i >= 0; i--) {
        value = value << 8 | bytes[i];
    }
    return value;
}

static uint32_t read_u32(const TfRecording *recording, uint64_t position) {
    return (uint32_t)(read_u64(recording, position) & 0xFFFFFFFFu);
}

static void pack(uint8_t *out, uint64_t value, int size) {
    for (int i = 0; i < size; i++) {
        out[i] = (uint8_t)(value >> (8 * i));
    }
}

/* ------------------------------------------------------------------ the base */

/* Copies the part of [address, address + size) that the base covers. */
static void apply_to_base(TfRecording *recording, uint64_t address, const uint8_t *bytes,
                          size_t size, bool from_journal, uint64_t position) {
    uint64_t start = recording->memory_start;
    uint64_t end = start + recording->memory_size;
    for (size_t i = 0; i < size; i++) {
        uint64_t byte_address = address + i;
        if (byte_address < start || byte_address >= end) {
            continue;
        }
        uint8_t value;
        if (from_journal) {
            tf_recording_read(recording, position + i, &value, 1);
        } else {
            value = bytes[i];
        }
        recording->base[byte_address - start] = value;
    }
}

void tf_recording_patch_base(TfRecording *recording, uint64_t address, const uint8_t *bytes,
                             size_t size) {
    apply_to_base(recording, address, bytes, size, false, 0);
}

/* Drops the oldest record; a write goes into the base and moves base_tick past it. */
static void drop_oldest(TfRecording *recording) {
    TfRecord record;
    if (!tf_recording_first(recording, &record)) {
        return;
    }
    if (record.kind == TF_RECORD_WRITE) {
        TfWrite write;
        tf_recording_write(recording, &record, &write);
        apply_to_base(recording, write.address, nullptr, write.size, true, write.data);
        if (write.tick + 1 > recording->base_tick) {
            recording->base_tick = write.tick + 1;
        }
        recording->write_count -= 1;
        recording->dropped_writes += 1;
    } else {
        recording->run_count -= 1;
        recording->dropped_runs += 1;
    }
    recording->first = record.position + RECORD_OVERHEAD + record.size;
}

/* Appends a record whose payload is `header` then `data`, dropping old ones for room. The
   callers keep every record under a quarter of the journal. */
static void append(TfRecording *recording, TfRecordKind kind, const uint8_t *header,
                   size_t header_size, const uint8_t *data, size_t data_size) {
    size_t size = header_size + data_size;
    while (recording->end + RECORD_OVERHEAD + size - recording->first > recording->journal_size) {
        drop_oldest(recording);
    }
    uint8_t size_bytes[4];
    pack(size_bytes, size, 4);
    uint8_t kind_byte = kind;
    uint64_t position = recording->end;
    put_bytes(recording, position, &kind_byte, 1);
    put_bytes(recording, position + 1, size_bytes, 4);
    put_bytes(recording, position + 5, header, header_size);
    put_bytes(recording, position + 5 + header_size, data, data_size);
    put_bytes(recording, position + 5 + size, size_bytes, 4);
    recording->end = position + RECORD_OVERHEAD + size;
}

/* ------------------------------------------------------------------ feeding */

static void append_run(TfRecording *recording, const TfRun *run) {
    uint8_t payload[RUN_PAYLOAD];
    pack(payload, run->tick, 8);
    pack(payload + 8, run->count, 4);
    pack(payload + 12, run->segment, 4);
    pack(payload + 16, run->start, 8);
    pack(payload + 24, run->last, 8);
    append(recording, TF_RECORD_RUN, payload, sizeof payload, nullptr, 0);
    recording->run_count += 1;
}

uint64_t tf_recording_instruction(TfRecording *recording, uint32_t segment, uint64_t address,
                                  bool continues_run) {
    TfRun *open = &recording->open;
    if (recording->has_open && continues_run && open->segment == segment) {
        open->count += 1;
        open->last = address;
    } else {
        tf_recording_close_run(recording);
        *open = (TfRun){ .tick = recording->now_tick, .count = 1, .segment = segment,
                         .start = address, .last = address };
        recording->has_open = true;
    }
    return recording->now_tick++;
}

uint64_t tf_recording_open_run(TfRecording *recording, uint32_t segment, uint64_t start,
                               uint64_t last, uint32_t count) {
    tf_recording_close_run(recording);
    uint64_t tick = recording->now_tick;
    recording->open = (TfRun){ .tick = tick, .count = count, .segment = segment,
                               .start = start, .last = last };
    recording->has_open = true;
    recording->now_tick += count;
    return tick;
}

void tf_recording_close_run(TfRecording *recording) {
    if (recording->has_open) {
        append_run(recording, &recording->open);
        recording->has_open = false;
    }
}

void tf_recording_add_write(TfRecording *recording, uint64_t tick, uint64_t at,
                            uint64_t address, TfOrigin origin, const uint8_t *bytes,
                            size_t size) {
    if (size == 0) {
        return;
    }
    size_t piece_limit = recording->journal_size / 4 - RECORD_OVERHEAD - WRITE_HEADER;
    size_t done = 0;
    do {
        size_t piece = size - done < piece_limit ? size - done : piece_limit;
        uint8_t header[WRITE_HEADER];
        pack(header, tick, 8);
        pack(header + 8, at, 8);
        pack(header + 16, address + done, 8);
        header[24] = origin;
        append(recording, TF_RECORD_WRITE, header, sizeof header, bytes + done, piece);
        recording->write_count += 1;
        done += piece;
    } while (done < size);
}

/* ------------------------------------------------------------------ walking */

static void record_at(const TfRecording *recording, uint64_t position, TfRecord *record) {
    uint8_t kind;
    tf_recording_read(recording, position, &kind, 1);
    record->position = position;
    record->kind = (TfRecordKind)kind;
    record->size = read_u32(recording, position + 1);
}

static void record_ending_at(const TfRecording *recording, uint64_t end, TfRecord *record) {
    uint32_t size = read_u32(recording, end - 4);
    record_at(recording, end - RECORD_OVERHEAD - size, record);
}

bool tf_recording_first(const TfRecording *recording, TfRecord *record) {
    if (recording->first == recording->end) {
        return false;
    }
    record_at(recording, recording->first, record);
    return true;
}

bool tf_recording_next(const TfRecording *recording, TfRecord *record) {
    uint64_t next = record->position + RECORD_OVERHEAD + record->size;
    if (next >= recording->end) {
        return false;
    }
    record_at(recording, next, record);
    return true;
}

bool tf_recording_last(const TfRecording *recording, TfRecord *record) {
    if (recording->first == recording->end) {
        return false;
    }
    record_ending_at(recording, recording->end, record);
    return true;
}

bool tf_recording_previous(const TfRecording *recording, TfRecord *record) {
    if (record->position <= recording->first) {
        return false;
    }
    record_ending_at(recording, record->position, record);
    return true;
}

void tf_recording_run(const TfRecording *recording, const TfRecord *record, TfRun *run) {
    uint64_t payload = record->position + 5;
    run->tick = read_u64(recording, payload);
    run->count = read_u32(recording, payload + 8);
    run->segment = read_u32(recording, payload + 12);
    run->start = read_u64(recording, payload + 16);
    run->last = read_u64(recording, payload + 24);
}

void tf_recording_write(const TfRecording *recording, const TfRecord *record, TfWrite *write) {
    uint64_t payload = record->position + 5;
    write->tick = read_u64(recording, payload);
    write->at = read_u64(recording, payload + 8);
    write->address = read_u64(recording, payload + 16);
    uint8_t origin;
    tf_recording_read(recording, payload + 24, &origin, 1);
    write->origin = (TfOrigin)origin;
    write->size = (uint32_t)(record->size - WRITE_HEADER);
    write->data = payload + WRITE_HEADER;
}
