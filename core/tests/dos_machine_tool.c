/*
 * tests/dos_machine_tool.c — runs a script on the C machine and prints what happened, for
 * tests/test_core_dos_machine.py, which runs the same script on the Python machine and
 * compares the two outputs line by line.
 *
 * Usage: dos_machine_tool <folder>   (the machine's current folder; the script is on stdin)
 *
 * Script lines (numbers in decimal, text in hex):
 *     load <path-hex> <args-hex>      load a .COM or .EXE
 *     history <capacity>
 *     text <hex>                      dos_machine_feed_text
 *     key <ascii> <scan>              dos_machine_feed_key
 *     event <scan> <down> <extended>  dos_machine_key_event
 *     breakpoint <linear>
 *     watch <id> <start> <size> <kind 1..3>   (appends; all watches are set together)
 *     intbreak <number> <ah or -1>
 *     run <limit> <skip_breakpoint>   prints the stop
 *     undo <count>                    prints each refusal, or "undone"
 *     dump                            prints the machine state
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dos/machine.h"

static DosMachine machine;
static char line[1 << 20];

static Str from_hex(Arena *arena, const char *hex) {
    size_t length = strlen(hex) / 2;
    char *bytes = arena_alloc(arena, length + 1);
    for (size_t i = 0; i < length; i++) {
        unsigned value;
        sscanf(hex + 2 * i, "%2x", &value);
        bytes[i] = (char)value;
    }
    return (Str){ bytes, length };
}

static void print_hex(const char *data, size_t length) {
    if (length == 0) {
        fputs("-", stdout);
    }
    for (size_t i = 0; i < length; i++) {
        printf("%02x", (unsigned char)data[i]);
    }
}

static const char *reason_name(DosStopReason reason) {
    static const char *const names[] = { "breakpoint", "step", "exited", "fault", "int3",
                                         "interrupted", "input", "watch", "intbreak" };
    return names[reason];
}

/* CRC-32 as zlib computes it, so the Python side can use zlib.crc32. */
static uint32_t crc32(const uint8_t *data, size_t length) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

static void print_stop(DosRunStop stop) {
    printf("stop %s %d %s ", reason_name(stop.reason), stop.exit_code,
           stop.fault_kind != nullptr ? stop.fault_kind : "-");
    print_hex(stop.message, strlen(stop.message));
    putchar('\n');
    if (stop.reason == DOS_STOP_WATCH) {
        const DosWatchHit *hit = &machine.watch_hit;
        printf("watchhit %d %u %s ", hit->id, hit->address, hit->is_read ? "r" : "w");
        size_t kept = hit->size < DOS_WATCH_OLD_CAPACITY ? hit->size : DOS_WATCH_OLD_CAPACITY;
        print_hex((const char *)hit->old, kept);
        putchar('\n');
    }
    if (stop.reason == DOS_STOP_INTBREAK) {
        printf("inthit %d %d\n", machine.int_hit.number, machine.int_hit.ah);
    }
}

static void dump(Arena *arena) {
    const DosCpu *cpu = &machine.cpu;
    printf("regs");
    for (int r = 0; r < 8; r++) {
        printf(" %08x", cpu->regs[r]);
    }
    printf("\nsegs");
    for (int s = 0; s < 6; s++) {
        printf(" %04x", cpu->segments[s]);
    }
    printf("\nip %04x flags %04x count %llu\n", cpu->ip, cpu->flags,
           (unsigned long long)cpu->instruction_count);
    printf("exited %d %d\n", machine.exited, machine.exit_code);
    Str output = dos_machine_output_text(&machine, arena);
    printf("output ");
    print_hex(output.data, output.length);
    putchar('\n');
    int row;
    int column;
    dos_machine_cursor(&machine, &row, &column);
    printf("video %d %d %d cursor %d %d\n", dos_machine_video_mode(&machine),
           dos_machine_columns(&machine), dos_machine_rows(&machine), row, column);
    for (int r = 0; r < dos_machine_rows(&machine) && dos_machine_video_mode(&machine) != 0x13;
         r++) {
        Str screen = dos_machine_screen_line(&machine, arena, r);
        printf("screen ");
        print_hex(screen.data, screen.length);
        putchar('\n');
    }
    printf("memory %08x\n", crc32(machine.memory, DOS_MEMORY_SIZE));
    printf("palette %08x\n", crc32(&machine.palette.colors[0][0], sizeof machine.palette));
    printf("blocks");
    for (int segment = 0; segment <= 0xFFFF; segment++) {     /* in address order */
        for (int i = 0; i < machine.block_count; i++) {
            if (machine.blocks[i].segment == segment) {
                printf(" %04x:%04x", segment, machine.blocks[i].paragraphs);
            }
        }
    }
    printf("\nhistory %zu keys %d pending %d stdin %d line %d\n",
           dos_machine_history_count(&machine), machine.key_count, machine.pending_scan,
           machine.stdin_length, machine.line_active ? machine.line_length : -1);
    printf("devices mask %02x isr %02x scan %02x full %d p61 %02x dac %d %d %d\n",
           machine.devices.pic_mask, machine.devices.pic_in_service, machine.devices.last_scan,
           machine.devices.port60_full, machine.devices.port61, machine.devices.dac_write_index,
           machine.devices.dac_read_index, machine.devices.dac_write_count);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: dos_machine_tool <folder>\n", stderr);
        return 2;
    }
    dos_machine_init(&machine, str_from_cstr(argv[1]), false, false);
    DosWatch watches[DOS_MAX_WATCHES];
    int watch_count = 0;
    DosIntBreak breaks[DOS_MAX_INT_BREAKS];
    int break_count = 0;

    while (fgets(line, sizeof line, stdin) != nullptr) {
        line[strcspn(line, "\r\n")] = '\0';
        Arena arena;
        arena_init(&arena, 64 * 1024);
        char word[32] = { 0 };
        sscanf(line, "%31s", word);
        const char *rest = line + strlen(word);
        while (*rest == ' ') {
            rest++;
        }

        if (strcmp(word, "load") == 0) {
            char path[4096];
            char args[1024] = "";
            sscanf(rest, "%4095s %1023s", path, args);
            Str args_text = strcmp(args, "-") == 0 ? (Str){ "", 0 } : from_hex(&arena, args);
            Error error;
            if (dos_machine_load_program_file(&machine, from_hex(&arena, path), args_text,
                                              &error)) {
                puts("loaded");
            } else {
                printf("error %s\n", error.message);
            }
        } else if (strcmp(word, "history") == 0) {
            dos_machine_enable_history(&machine, strtoull(rest, nullptr, 10));
        } else if (strcmp(word, "text") == 0) {
            dos_machine_feed_text(&machine, from_hex(&arena, rest));
        } else if (strcmp(word, "key") == 0) {
            int ascii;
            int scan;
            sscanf(rest, "%d %d", &ascii, &scan);
            dos_machine_feed_key(&machine, (uint8_t)ascii, scan);
        } else if (strcmp(word, "event") == 0) {
            int scan;
            int down;
            int extended;
            sscanf(rest, "%d %d %d", &scan, &down, &extended);
            dos_machine_key_event(&machine, (uint8_t)scan, down, extended);
        } else if (strcmp(word, "breakpoint") == 0) {
            dos_machine_set_breakpoint(&machine, (uint32_t)strtoul(rest, nullptr, 10), true);
        } else if (strcmp(word, "watch") == 0) {
            DosWatch *watch = &watches[watch_count++];
            int kind;
            sscanf(rest, "%d %u %u %d", &watch->id, &watch->start, &watch->size, &kind);
            watch->kind = (DosWatchKind)kind;
            dos_machine_set_watches(&machine, watches, watch_count);
        } else if (strcmp(word, "intbreak") == 0) {
            int number;
            int ah;
            sscanf(rest, "%d %d", &number, &ah);
            breaks[break_count++] = (DosIntBreak){ (uint8_t)number, (int16_t)ah };
            dos_machine_set_int_breaks(&machine, breaks, break_count);
        } else if (strcmp(word, "run") == 0) {
            unsigned long long limit;
            int skip;
            sscanf(rest, "%llu %d", &limit, &skip);
            print_stop(dos_machine_run(&machine, limit, skip, (DosRunUntil){ 0 }));
        } else if (strcmp(word, "undo") == 0) {
            int count = atoi(rest);
            for (int i = 0; i < count; i++) {
                const char *refusal = dos_machine_undo(&machine);
                if (refusal != nullptr) {
                    printf("refused %s\n", refusal);
                    break;
                }
            }
            puts("undone");
        } else if (strcmp(word, "dump") == 0) {
            dump(&arena);
        }
        arena_free(&arena);
        fflush(stdout);
    }
    dos_machine_free(&machine);
    return 0;
}
