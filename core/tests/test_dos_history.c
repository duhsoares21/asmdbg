/*
 * tests/test_dos_history.c — the entry ring and the circular journal: walking records both
 * ways, dropping the oldest entries when either fills up.
 */
#include <string.h>

#include "dos/history.h"
#include "tests/check.h"

static DosCpu cpu_with_ip(uint16_t ip) {
    DosCpu cpu = { 0 };
    cpu.ip = ip;
    return cpu;
}

static void test_records_walk_both_ways(void) {
    DosHistory history;
    dos_history_init(&history, 4, 256);
    DosCpu cpu = cpu_with_ip(0x100);
    dos_history_begin(&history, &cpu);
    dos_history_record(&history, 1, "ab", 2, nullptr, 0);
    dos_history_record(&history, 2, "x", 1, "yz", 2);
    dos_history_record(&history, 3, nullptr, 0, nullptr, 0);

    const DosHistoryEntry *entry = dos_history_entry(&history, 1);
    CHECK(entry != nullptr && entry->cpu.ip == 0x100);
    DosHistoryRecord walk;
    char payload[8] = { 0 };
    CHECK(dos_history_first_record(&history, entry, &walk) && walk.kind == 1 && walk.size == 2);
    CHECK(dos_history_next_record(&history, entry, &walk) && walk.kind == 2 && walk.size == 3);
    dos_history_read(&history, walk.payload, payload, walk.size);
    CHECK(memcmp(payload, "xyz", 3) == 0);
    CHECK(dos_history_next_record(&history, entry, &walk) && walk.kind == 3 && walk.size == 0);
    CHECK(!dos_history_next_record(&history, entry, &walk));

    CHECK(dos_history_last_record(&history, entry, &walk) && walk.kind == 3);
    CHECK(dos_history_previous_record(&history, entry, &walk) && walk.kind == 2);
    CHECK(dos_history_previous_record(&history, entry, &walk) && walk.kind == 1);
    CHECK(!dos_history_previous_record(&history, entry, &walk));
    dos_history_free(&history);
}

static void test_ring_drops_the_oldest_entries(void) {
    DosHistory history;
    dos_history_init(&history, 3, 1024);
    for (uint16_t ip = 1; ip <= 5; ip++) {
        DosCpu cpu = cpu_with_ip(ip);
        dos_history_begin(&history, &cpu);
        dos_history_record(&history, 0, &ip, sizeof ip, nullptr, 0);
    }
    CHECK(history.count == 3);
    CHECK(dos_history_entry(&history, 1)->cpu.ip == 5);
    CHECK(dos_history_entry(&history, 3)->cpu.ip == 3);
    CHECK(dos_history_entry(&history, 4) == nullptr);
    dos_history_pop(&history);
    CHECK(history.count == 2 && dos_history_entry(&history, 1)->cpu.ip == 4);
    dos_history_clear(&history);
    CHECK(dos_history_entry(&history, 1) == nullptr);
    dos_history_free(&history);
}

static void test_journal_wraps_and_drops_by_size(void) {
    DosHistory history;
    dos_history_init(&history, 100, 64);        /* room for about four 7-byte records */
    uint8_t data[7];
    for (uint16_t ip = 0; ip < 20; ip++) {
        DosCpu cpu = cpu_with_ip(ip);
        dos_history_begin(&history, &cpu);
        memset(data, (int)ip, sizeof data);
        dos_history_record(&history, 9, data, sizeof data, nullptr, 0);
    }
    CHECK(history.count == 4);                  /* 4 x 16 bytes fill the 64 */
    const DosHistoryEntry *newest = dos_history_entry(&history, 1);
    DosHistoryRecord walk;
    CHECK(dos_history_last_record(&history, newest, &walk) && walk.size == 7);
    dos_history_read(&history, walk.payload, data, sizeof data);
    CHECK(data[0] == 19 && data[6] == 19);       /* read back across the wrap */

    /* A record larger than the whole journal loses the entry being written, not the others. */
    DosCpu cpu = cpu_with_ip(99);
    dos_history_begin(&history, &cpu);
    uint8_t big[100] = { 0 };
    dos_history_record(&history, 9, big, sizeof big, nullptr, 0);
    CHECK(history.current_lost && history.count == 4);
    CHECK(dos_history_entry(&history, 1)->cpu.ip == 19);
    dos_history_record(&history, 9, data, sizeof data, nullptr, 0);     /* ignored */
    CHECK(history.count == 4);
    dos_history_free(&history);
}

int main(void) {
    test_records_walk_both_ways();
    test_ring_drops_the_oldest_entries();
    test_journal_wraps_and_drops_by_size();
    return check_exit_code();
}
