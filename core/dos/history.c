/*
 * dos/history.c — the entry ring and the circular journal.
 *
 * Journal positions grow forever (64 bits do not run out); the byte at position p lives at
 * journal[p % journal_size]. The journal holds the records from the oldest entry's start to
 * the newest entry's end, which never spans more than journal_size bytes.
 */
#include "dos/history.h"

#include <string.h>

constexpr size_t RECORD_OVERHEAD = 1 + 4 + 4;

void dos_history_init(DosHistory *history, size_t capacity, size_t journal_size) {
    *history = (DosHistory){ .capacity = capacity, .journal_size = journal_size };
    arena_init(&history->arena, 64 * 1024);
    history->entries = arena_alloc(&history->arena, capacity * sizeof *history->entries);
    history->journal = arena_alloc(&history->arena, journal_size);
}

void dos_history_free(DosHistory *history) {
    arena_free(&history->arena);
    *history = (DosHistory){ 0 };
}

static DosHistoryEntry *entry_at(const DosHistory *history, size_t index) {
    return &history->entries[(history->first + index) % history->capacity];
}

static DosHistoryEntry *newest(const DosHistory *history) {
    return entry_at(history, history->count - 1);
}

static void drop_oldest(DosHistory *history) {
    history->first = (history->first + 1) % history->capacity;
    history->count -= 1;
}

void dos_history_begin(DosHistory *history, const DosCpu *cpu) {
    uint64_t start = history->count > 0 ? newest(history)->journal_end : 0;
    if (history->count == history->capacity) {
        drop_oldest(history);
    }
    history->count += 1;
    DosHistoryEntry *entry = newest(history);
    entry->journal_start = start;
    entry->journal_end = start;
    memcpy(entry->cpu.regs, cpu->regs, sizeof cpu->regs);
    memcpy(entry->cpu.segments, cpu->segments, sizeof cpu->segments);
    entry->cpu.ip = cpu->ip;
    entry->cpu.flags = cpu->flags;
    entry->cpu.instruction_count = cpu->instruction_count;
    history->current_lost = false;
}

static void write_bytes(DosHistory *history, uint64_t position, const void *data, size_t size) {
    if (size == 0) {
        return;
    }
    const uint8_t *bytes = data;
    size_t at = (size_t)(position % history->journal_size);
    size_t first_part = history->journal_size - at < size ? history->journal_size - at : size;
    memcpy(history->journal + at, bytes, first_part);
    memcpy(history->journal, bytes + first_part, size - first_part);
}

void dos_history_read(const DosHistory *history, uint64_t position, void *buffer, size_t size) {
    if (size == 0) {
        return;
    }
    uint8_t *bytes = buffer;
    size_t at = (size_t)(position % history->journal_size);
    size_t first_part = history->journal_size - at < size ? history->journal_size - at : size;
    memcpy(bytes, history->journal + at, first_part);
    memcpy(bytes + first_part, history->journal, size - first_part);
}

void dos_history_record(DosHistory *history, uint8_t kind, const void *header,
                        size_t header_size, const void *data, size_t data_size) {
    if (history->count == 0 || history->current_lost) {
        return;
    }
    size_t size = header_size + data_size;
    DosHistoryEntry *entry = newest(history);
    uint64_t end = entry->journal_end + RECORD_OVERHEAD + size;

    /* An entry that cannot fit even alone is given up; the older ones stay. */
    if (end - entry->journal_start > history->journal_size) {
        history->count -= 1;
        history->current_lost = true;
        return;
    }
    /* Otherwise make room by dropping the oldest entries. */
    while (end - entry_at(history, 0)->journal_start > history->journal_size) {
        drop_oldest(history);
    }

    uint32_t size32 = (uint32_t)size;
    uint64_t position = entry->journal_end;
    write_bytes(history, position, &kind, 1);
    write_bytes(history, position + 1, &size32, 4);
    write_bytes(history, position + 5, header, header_size);
    write_bytes(history, position + 5 + header_size, data, data_size);
    write_bytes(history, position + 5 + size, &size32, 4);
    entry->journal_end = end;
}

const DosHistoryEntry *dos_history_entry(const DosHistory *history, size_t index_from_end) {
    if (index_from_end == 0 || index_from_end > history->count) {
        return nullptr;
    }
    return entry_at(history, history->count - index_from_end);
}

void dos_history_pop(DosHistory *history) {
    if (history->count > 0) {
        history->count -= 1;
    }
}

void dos_history_clear(DosHistory *history) {
    history->first = 0;
    history->count = 0;
    history->current_lost = false;
}

/* ------------------------------------------------------------------ walking records */

static void read_record_at(const DosHistory *history, uint64_t position, DosHistoryRecord *record) {
    uint32_t size32;
    record->position = position;
    dos_history_read(history, position, &record->kind, 1);
    dos_history_read(history, position + 1, &size32, 4);
    record->size = size32;
    record->payload = position + 5;
}

bool dos_history_first_record(const DosHistory *history, const DosHistoryEntry *entry,
                              DosHistoryRecord *record) {
    if (entry->journal_start == entry->journal_end) {
        return false;
    }
    read_record_at(history, entry->journal_start, record);
    return true;
}

bool dos_history_next_record(const DosHistory *history, const DosHistoryEntry *entry,
                             DosHistoryRecord *record) {
    uint64_t next = record->payload + record->size + 4;
    if (next >= entry->journal_end) {
        return false;
    }
    read_record_at(history, next, record);
    return true;
}

/* The record that ends at `end`, found through its trailer. */
static void read_record_ending_at(const DosHistory *history, uint64_t end,
                                  DosHistoryRecord *record) {
    uint32_t size32;
    dos_history_read(history, end - 4, &size32, 4);
    read_record_at(history, end - RECORD_OVERHEAD - size32, record);
}

bool dos_history_last_record(const DosHistory *history, const DosHistoryEntry *entry,
                             DosHistoryRecord *record) {
    if (entry->journal_start == entry->journal_end) {
        return false;
    }
    read_record_ending_at(history, entry->journal_end, record);
    return true;
}

bool dos_history_previous_record(const DosHistory *history, const DosHistoryEntry *entry,
                                 DosHistoryRecord *record) {
    if (record->position <= entry->journal_start) {
        return false;
    }
    read_record_ending_at(history, record->position, record);
    return true;
}
