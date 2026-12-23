/*
 * server/timeflow_rates.c — how fast a recording of an x86-64 program fills its ring (phase
 * FX4b1). See timeflow.h.
 *
 * The estimate in the Gravar options ("the ring of N keeps the last ~T") and the share of
 * the ring that goes to the screen used fixed rates measured once on one game. Programs
 * differ a lot (the same game took 0.82 MB/s in docs/timeflow/MEDICAO2.md and ~1.9 MB/s
 * playing, phase FX3c2), so each recording now measures its own rates and keeps them beside
 * the recording build, in ROOT/build-timeflow/timeflow-rates.json:
 *
 *     {"version": 1, "ring": {"mb_s": X, "seconds": S}, "screen_30": {...}, "screen_60": {...}}
 *
 * ring = block ids + write journal, screen_R = the captures compressed at R a second, each
 * over the seconds the program ran recording (pauses left out). A stream is measured only
 * when the recording ran at least MIN_SECONDS. Without a measurement of the project the
 * default rates below are used, and the answer says so.
 */
#include "server/timeflow.h"

#include "base/clock.h"
#include "base/file.h"
#include "base/json.h"
#include "server/protocol.h"
#include "toolchain/timeflow_build.h"

/* Default rates in MB/s: block ids + journal (the highest measured: a game being played,
   phase FX3c2) and the captures at 30 and 60 a second (docs/timeflow/MEDICAO2.md). */
constexpr double DEFAULT_RING = 1.9;
constexpr double DEFAULT_SCREEN_30 = 1.08;
constexpr double DEFAULT_SCREEN_60 = 2.16;
constexpr double MIN_SECONDS = 2.0;
constexpr double MEGABYTE = 1048576.0;

static const char RATES_FILE[] = "timeflow-rates.json";

static const char *stream_key(int stream) {
    return stream == TIMEFLOW_RATE_RING ? "ring"
           : stream == TIMEFLOW_RATE_SCREEN_30 ? "screen_30"
                                               : "screen_60";
}

static Str rates_path(Arena *arena, Str root) {
    return file_join(arena, toolchain_timeflow_folder(arena, root), str_from_cstr(RATES_FILE));
}

static double number_of(const Value *value) {
    return value == nullptr ? 0
           : value->kind == VALUE_FLOAT ? value->number
           : value->kind == VALUE_INTEGER ? (double)value->integer
                                          : 0;
}

TimeflowRates timeflow_rates_load(Arena *arena, Str root) {
    TimeflowRates rates = {
        .mb_s = { DEFAULT_RING, DEFAULT_SCREEN_30, DEFAULT_SCREEN_60 },
    };
    Str text;
    Value *file;
    Error ignored;
    if (root.length == 0 || !file_read_all(arena, rates_path(arena, root), &text, &ignored)
        || !json_parse(arena, text, &file, &ignored) || file->kind != VALUE_OBJECT) {
        return rates;
    }
    for (int stream = 0; stream < TIMEFLOW_RATE_STREAMS; stream++) {
        const Value *item = value_object_get(file, str_from_cstr(stream_key(stream)));
        if (item == nullptr || item->kind != VALUE_OBJECT) {
            continue;
        }
        double mb_s = number_of(value_object_get(item, STR_LIT("mb_s")));
        double seconds = number_of(value_object_get(item, STR_LIT("seconds")));
        if (mb_s > 0 && seconds >= MIN_SECONDS) {
            rates.mb_s[stream] = mb_s;
            rates.seconds[stream] = seconds;
            rates.is_measured[stream] = true;
        }
    }
    return rates;
}

static void save(Arena *arena, Str root, const TimeflowRates *rates) {
    Value *file = value_new_object(arena);
    protocol_set_integer(file, arena, "version", 1);
    for (int stream = 0; stream < TIMEFLOW_RATE_STREAMS; stream++) {
        if (!rates->is_measured[stream]) {
            continue;
        }
        Value *item = value_new_object(arena);
        protocol_set(item, "mb_s", value_new_float(arena, rates->mb_s[stream]));
        protocol_set(item, "seconds", value_new_float(arena, rates->seconds[stream]));
        protocol_set(file, stream_key(stream), item);
    }
    StrBuilder text;
    str_builder_init(&text, arena);
    json_write(&text, file, 2);
    str_builder_append_char(&text, '\n');
    Error ignored;
    (void)file_write_all(rates_path(arena, root), str_builder_result(&text), &ignored);
}

/* Seconds the program ran recording up to `end` (clock_seconds), pauses left out. */
static double active_seconds(const Server *server, double end) {
    return end - server->flow_x64_started - server->flow_x64_paused_seconds;
}

void timeflow_rates_measure(Server *server, Arena *arena, double end) {
    Str root = timeflow_x64_project_root(server->flow_x64_map.program);
    double seconds = active_seconds(server, end);
    if (root.length == 0 || seconds < MIN_SECONDS) {
        return;
    }
    const TfxHeader *header = server->flow_x64_ring.header;
    uint64_t start = header->view + header->chunk_offset
                     + header->current * (header->chunk_size + TFX_GUARD_BYTES);
    uint64_t in_current = header->position >= start ? header->position - start : 0;
    uint64_t produced = (header->sequence - 1) * header->chunk_size + in_current;
    TimeflowRates rates = timeflow_rates_load(arena, root);
    rates.mb_s[TIMEFLOW_RATE_RING] = (double)produced / MEGABYTE / seconds;
    rates.seconds[TIMEFLOW_RATE_RING] = seconds;
    rates.is_measured[TIMEFLOW_RATE_RING] = true;
    int rate = server->flow_x64_screen_rate;
    if (rate == 30 || rate == 60) {
        int stream = rate == 30 ? TIMEFLOW_RATE_SCREEN_30 : TIMEFLOW_RATE_SCREEN_60;
        mutex_lock(&server->flow_x64_capture_lock);
        uint64_t bytes = server->flow_x64_screen_bytes;
        mutex_unlock(&server->flow_x64_capture_lock);
        rates.mb_s[stream] = (double)bytes / MEGABYTE / seconds;
        rates.seconds[stream] = seconds;
        rates.is_measured[stream] = true;
    }
    save(arena, root, &rates);
}

Value *timeflow_rates_value(Arena *arena, const TimeflowRates *rates) {
    Value *result = value_new_object(arena);
    for (int stream = 0; stream < TIMEFLOW_RATE_STREAMS; stream++) {
        Value *item = value_new_object(arena);
        protocol_set(item, "mb_s", value_new_float(arena, rates->mb_s[stream]));
        protocol_set_bool(item, arena, "measured", rates->is_measured[stream]);
        protocol_set(item, "seconds", value_new_float(arena, rates->seconds[stream]));
        protocol_set(result, stream_key(stream), item);
    }
    return result;
}

bool timeflow_x64_rates(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    Str root = protocol_optional_string(args, "root", (Str){ 0 });
    if (root.length == 0 && server->has_project) {
        root = server->project.root;
    }
    if (root.length == 0) {
        error_set(error, "informe 'root' (nenhum projeto aberto)");
        return false;
    }
    TimeflowRates rates = timeflow_rates_load(arena, file_full_path(arena, root));
    *result = timeflow_rates_value(arena, &rates);
    return true;
}
