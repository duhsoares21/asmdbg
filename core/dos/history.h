/*
 * dos/history.h — the undo journal behind stepping backwards.
 *
 * Before each instruction the machine opens an entry with the CPU's registers; while the
 * instruction runs, everything else it changes is journaled in that entry as records: the
 * old value of a memory byte, a key taken from the queue, the device state, and so on. Undo
 * plays the last entry's records back from newest to oldest and restores the registers.
 *
 * What a record means is the machine's business: here a record is a kind (one byte the
 * machine chooses) and a payload. Records live in a circular journal of fixed size, and the
 * entries in a ring of fixed capacity; when either fills up, the oldest entries are dropped,
 * so the history always reaches back as far as memory allows.
 *
 * Each record is stored as [kind][payload size, 4 bytes][payload][payload size, 4 bytes],
 * so it can be walked forwards (from its header) and backwards (from its trailer).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "dos/cpu.h"

typedef struct {
    uint32_t regs[8];
    uint16_t segments[6];
    uint16_t ip;
    uint16_t flags;
    uint64_t instruction_count;
} DosCpuSnapshot;

typedef struct {
    DosCpuSnapshot cpu;
    uint64_t journal_start;     /* position of the first record, counted from the start of
                                   the journal's life (never wrapped) */
    uint64_t journal_end;
} DosHistoryEntry;

typedef struct {
    Arena arena;
    DosHistoryEntry *entries;   /* ring of `capacity` entries */
    size_t capacity;
    size_t first;               /* index of the oldest entry */
    size_t count;
    uint8_t *journal;           /* `journal_size` bytes, a power of two */
    size_t journal_size;
    bool current_lost;          /* the open entry outgrew the journal and was dropped */
} DosHistory;

/* A position inside one entry's records, for walking them. */
typedef struct {
    uint64_t position;
    uint8_t kind;
    size_t size;                /* payload size */
    uint64_t payload;           /* position of the payload */
} DosHistoryRecord;

void dos_history_init(DosHistory *history, size_t capacity, size_t journal_size);
void dos_history_free(DosHistory *history);

/* Opens a new entry (the newest) with the CPU's registers, dropping the oldest one when the
   ring is full. */
void dos_history_begin(DosHistory *history, const DosCpu *cpu);

/* Adds a record to the newest entry. Its payload is `header` followed by `data` (either may
   be nullptr with size 0), so a fixed part and a run of bytes need no copy into one buffer.
   Older entries are dropped to make room. If the newest entry would not fit in the journal
   even alone, it is dropped instead (the older ones stay), and records are ignored until
   the next dos_history_begin. */
void dos_history_record(DosHistory *history, uint8_t kind, const void *header,
                        size_t header_size, const void *data, size_t data_size);

/* Entry `index_from_end` (1 = newest), or nullptr if the history is shorter. */
const DosHistoryEntry *dos_history_entry(const DosHistory *history, size_t index_from_end);

/* Removes the newest entry; its records are no longer reachable. */
void dos_history_pop(DosHistory *history);

void dos_history_clear(DosHistory *history);

/* Walking an entry's records. The first/last functions start a walk; next/previous move it.
   Each returns false when there is no such record. */
bool dos_history_first_record(const DosHistory *history, const DosHistoryEntry *entry,
                              DosHistoryRecord *record);
bool dos_history_next_record(const DosHistory *history, const DosHistoryEntry *entry,
                             DosHistoryRecord *record);
bool dos_history_last_record(const DosHistory *history, const DosHistoryEntry *entry,
                             DosHistoryRecord *record);
bool dos_history_previous_record(const DosHistory *history, const DosHistoryEntry *entry,
                                 DosHistoryRecord *record);

/* Copies `size` bytes of the journal from `position` (a record's payload, or a part of it)
   into `buffer`. */
void dos_history_read(const DosHistory *history, uint64_t position, void *buffer, size_t size);
