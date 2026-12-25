/*
 * server/timeflow_capture.c — the screen of a recorded x86-64 program (phase FX3b): the
 * thread that captures its window while it runs, the frame each tick belongs to, and the
 * capture shown at a tick. See timeflow.h and timeflow/screens.h.
 *
 * The thread wakes 30 or 60 times a second, reads the frame counter the program's recorder
 * publishes (the passes through the frame marker), and captures the window only when a new
 * frame began since the last capture: a program slower than the rate gets at most one
 * capture per frame, and a paused program none. The capture is tagged with the frame
 * running when it returned: PrintWindow waits until the program's window thread answers
 * (measured: about a whole frame of a program at 10 fps), so the image comes from that
 * frame, not from the one running when the capture was asked. Captures are compressed (base/compress) into the server's
 * TfScreens, whose budget is the part of the ring the user gave to the screen.
 */
#include "server/timeflow.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <dwmapi.h>

#include "base/clock.h"
#include "base/compress.h"
#include "base/file.h"
#include "base/window_capture.h"
#include "server/protocol.h"
#include "timeflow/replay.h"
#include "timeflow/tflow.h"

static double seen_at[200000];
static volatile LONG probe_stop;
static double qpc_now(void) { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return (double)c.QuadPart / (double)f.QuadPart; }
static DWORD WINAPI watch(void *p) {
    const TfxHeader *h = p; uint64_t last = 0;
    while (!probe_stop) { uint64_t f = h->frames; if (f != last && f < 200000) { double t = qpc_now(); for (uint64_t k = last + 1; k <= f; k++) seen_at[k] = t; last = f; } YieldProcessor(); }
    return 0;
}

/* Looks for the window again at most this often while there is none. */
constexpr double FIND_PERIOD = 0.25;

static void capture_loop(void *argument) {
    Server *server = argument;
    window_capture_thread_setup();
    WindowCapture capture = { 0 };
    const TfxHeader *header = server->flow_x64_ring.header;
    uint32_t process = process_id(&server->flow_x64_process);
    double period = 1.0 / server->flow_x64_screen_rate;
    CreateThread(NULL, 0, watch, (void *)header, 0, NULL);
    const char *mode = getenv("CAPMODE"); int flush = mode ? atoi(mode) : 0;
    double next = clock_seconds();
    double next_find = 0;
    bool has_frame = false;
    uint64_t last_frame = 0;
    Arena scratch;
    arena_init(&scratch, 1u << 20);
    while (!server->flow_x64_capture_stop) {
        double now = clock_seconds();
        if (now < next) {
            double wait = next - now;
            clock_sleep(wait < 0.002 ? wait : 0.002);
            continue;
        }
        next = next + period > now ? next + period : now + period;
        int exit_code;
        if (header->exited != 0 || process_has_exited(&server->flow_x64_process, &exit_code)) {
            break;
        }
        uint64_t before = header->frames;
        if (header->paused != 0 || (has_frame && before == last_frame)) {
            mutex_lock(&server->flow_x64_capture_lock);
            server->flow_x64_captures_skipped += header->paused == 0;
            mutex_unlock(&server->flow_x64_capture_lock);
            continue;
        }
        if (!window_capture_is_alive(&capture)) {
            if (now < next_find) {
                continue;
            }
            next_find = now + FIND_PERIOD;
            if (!window_capture_find(&capture, process)) {
                continue;
            }
        }
        double began = clock_seconds();
        if (flush & 1) DwmFlush();
        uint64_t f1 = header->frames;
        double t0 = qpc_now();
        bool is_grabbed = window_capture_grab(&capture);
        double t1 = qpc_now();
        uint64_t after = header->frames;
        DWM_TIMING_INFO ti = { .cbSize = sizeof ti }; LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
        HRESULT hr = DwmGetCompositionTimingInfo(NULL, &ti);
        if (is_grabbed) {
            const uint8_t *px = (const uint8_t *)capture.pixels + ((size_t)capture.height / 2 * (size_t)capture.width + (size_t)capture.width / 2) * 4;
            int sh = px[0] == 128 ? px[2] + 256 * px[1] : 0;
            fprintf(stderr, "RAW %d %.2f", (int)(sh - (int)f1), (t0 - t1) * 1000);
            for (int k = 0; k <= 3; k++) fprintf(stderr, " %.2f", f1 + (uint64_t)k <= after ? (seen_at[f1 + (uint64_t)k] - t1) * 1000 : 999.0);
            fprintf(stderr, "\n");
            fprintf(stderr, "CAP %llu %llu %d %.2f %.2f %.2f %.2f %.2f %.2f\n", (unsigned long long)f1, (unsigned long long)after, sh, (t1 - t0) * 1000,
              (seen_at[sh] - t1) * 1000, sh + 1 <= (int)after ? (seen_at[sh + 1] - t1) * 1000 : 999.0, hr ? 0 : ((double)ti.qpcVBlank / (double)qf.QuadPart - t1) * 1000, hr ? 0 : ((double)ti.qpcCompose / (double)qf.QuadPart - t1) * 1000, (double)ti.qpcRefreshPeriod * 1000 / (double)qf.QuadPart);
        }
        Str packed = { 0 };
        Error ignored;
        size_t size = (size_t)capture.width * (size_t)capture.height * 4;
        bool is_packed = is_grabbed
                         && compress_fast(&scratch, capture.pixels, size, &packed, &ignored);
        double spent = clock_seconds() - began;
        uint64_t frame = header->frames;
        uint32_t milliseconds = (uint32_t)((began - server->flow_x64_started) * 1000.0);
        mutex_lock(&server->flow_x64_capture_lock);
        server->flow_x64_capture_seconds += spent;
        if (is_packed) {
            (void)tf_screens_add(&server->flow_x64_screens, frame, milliseconds,
                                 (uint32_t)capture.width, (uint32_t)capture.height, packed);
            server->flow_x64_captures_taken += 1;
            server->flow_x64_screen_bytes += packed.length;
            has_frame = true;
            last_frame = frame;
        } else {
            server->flow_x64_capture_failures += 1;
        }
        mutex_unlock(&server->flow_x64_capture_lock);
        arena_free(&scratch);
        arena_init(&scratch, 1u << 20);
    }
    arena_free(&scratch);
    window_capture_close(&capture);
}

void timeflow_capture_start(Server *server, int rate, size_t budget) {
    tf_screens_init(&server->flow_x64_screens, budget);
    server->flow_x64_screen_rate = rate;
    server->flow_x64_captures_taken = 0;
    server->flow_x64_captures_skipped = 0;
    server->flow_x64_capture_failures = 0;
    server->flow_x64_capture_seconds = 0;
    server->flow_x64_capture_stop = false;
    if (rate > 0) {
        thread_start(&server->flow_x64_capture_thread, capture_loop, server);
        server->has_flow_x64_capture = true;
    }
}

void timeflow_capture_stop(Server *server) {
    if (server->has_flow_x64_capture) {
        server->flow_x64_capture_stop = true;
        thread_join(&server->flow_x64_capture_thread);
        server->has_flow_x64_capture = false;
    }
}

/* ------------------------------------------------------------------ frames */

/* The passes through `address` (none for 0), kept in `ticks` (from `arena`) until the
   recording or the address changes. */
static const Vec *passes_kept(const TimeflowView *view, uint64_t address, Arena *arena,
                              Vec *ticks, const TfRecording **kept_for, uint64_t key_kept[3]) {
    const TfRecording *recording = view->recording;
    uint64_t key[3] = { recording->base_tick, recording->now_tick,
                        recording->run_count + address };
    if (*kept_for == recording && memcmp(key_kept, key, sizeof key) == 0) {
        return ticks;
    }
    arena_free(arena);
    arena_init(arena, 64 * 1024);
    if (address != 0) {
        tf_replay_passes(recording, arena, address, timeflow_index_in_run, (void *)view, ticks);
    } else {
        vec_init(ticks, arena, sizeof(uint64_t));
    }
    *kept_for = recording;
    memcpy(key_kept, key, sizeof key);
    return ticks;
}

const Vec *timeflow_frame_ticks(Server *server, const TimeflowView *view) {
    return passes_kept(view, view->info->frame_address, &server->flow_frame_arena,
                       &server->flow_frame_ticks, &server->flow_frame_recording,
                       server->flow_frame_key);
}

/* The frame the captures count at `tick`: by the marker they were taken with. */
static uint64_t capture_frame_at(Server *server, const TimeflowView *view, uint64_t tick) {
    const TfInfo *info = view->info;
    if (info->capture_address == 0) {
        return timeflow_frame_at(view, timeflow_frame_ticks(server, view), tick);
    }
    const Vec *ticks = passes_kept(view, info->capture_address, &server->flow_capture_arena,
                                   &server->flow_capture_ticks,
                                   &server->flow_capture_recording, server->flow_capture_key);
    return timeflow_frame_number(ticks, info->capture_first_frame, tick);
}

uint64_t timeflow_frame_at(const TimeflowView *view, const Vec *ticks, uint64_t tick) {
    return timeflow_frame_number(ticks, view->info->first_frame, tick);
}

uint64_t timeflow_frame_number(const Vec *ticks, uint64_t first, uint64_t tick) {
    size_t low = 0;
    size_t high = ticks->count;
    while (low < high) {        /* passes at or before `tick` */
        size_t middle = low + (high - low) / 2;
        if (*(uint64_t *)vec_at(ticks, middle) <= tick) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low == 0) {
        return first > 0 ? first - 1 : 0;
    }
    return first + low - 1;
}

void timeflow_set_frame_info(Value *object, Arena *arena, const TimeflowView *view) {
    if (view->info->frame_address != 0) {
        protocol_set_unsigned(object, arena, "frame_addr", view->info->frame_address);
        protocol_set_unsigned(object, arena, "first_frame", view->info->first_frame);
    } else {
        protocol_set_null(object, arena, "frame_addr");
    }
    size_t captures = 0;
    if (view->screens != nullptr) {
        if (view->screens_lock != nullptr) {
            mutex_lock(view->screens_lock);
        }
        captures = tf_screens_count(view->screens);
        if (view->screens_lock != nullptr) {
            mutex_unlock(view->screens_lock);
        }
    }
    protocol_set_unsigned(object, arena, "captures", captures);
}

/* ------------------------------------------------------------------ showing a capture */

Value *timeflow_capture_value(Arena *arena, const TfCapture *capture, int64_t max_width,
                              int64_t max_height, bool with_pixels) {
    Value *shape = value_new_object(arena);
    protocol_set_unsigned(shape, arena, "capture_frame", capture->frame);
    protocol_set_unsigned(shape, arena, "ms", capture->milliseconds);
    protocol_set_unsigned(shape, arena, "width", capture->width);
    protocol_set_unsigned(shape, arena, "height", capture->height);
    uint32_t step = 1;
    while ((max_width > 0 && capture->width / step > (uint64_t)max_width)
           || (max_height > 0 && capture->height / step > (uint64_t)max_height)) {
        step += 1;
    }
    uint32_t width = capture->width / step;
    uint32_t height = capture->height / step;
    protocol_set_unsigned(shape, arena, "shown_width", width);
    protocol_set_unsigned(shape, arena, "shown_height", height);
    if (!with_pixels) {
        return shape;
    }
    size_t size = (size_t)capture->width * capture->height * 4;
    uint8_t *pixels = arena_alloc(arena, size);
    Error ignored;
    if (!compress_expand(capture->data, pixels, size, &ignored)) {
        protocol_set_null(shape, arena, "bgra");
        return shape;
    }
    if (step > 1) {
        uint32_t *in = (uint32_t *)pixels;
        uint32_t *out = (uint32_t *)pixels;  /* row y of the result never passes row y*step */
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x++) {
                out[(size_t)y * width + x] = in[(size_t)y * step * capture->width + x * step];
            }
        }
    }
    protocol_set_string(shape, arena, "bgra",
                        protocol_base64(arena, (Str){ (const char *)pixels,
                                                      (size_t)width * height * 4 }));
    return shape;
}

bool timeflow_screen_capture(Server *server, Arena *arena, const TimeflowView *view,
                             uint64_t tick, const Value *args, Value **result, Error *error) {
    bool has_size;
    int64_t max_width = 0;
    int64_t max_height = 0;
    if (!protocol_optional_integer(args, "max_width", &has_size, &max_width, error)
        || !protocol_optional_integer(args, "max_height", &has_size, &max_height, error)) {
        return false;
    }
    uint64_t frame = capture_frame_at(server, view, tick);
    *result = nullptr;
    if (view->screens_lock != nullptr) {
        mutex_lock(view->screens_lock);
    }
    const TfCapture *capture = view->info->frame_address != 0
                                   ? tf_screens_find(view->screens, frame)
                                   : nullptr;
    size_t count = tf_screens_count(view->screens);
    if (capture != nullptr) {
        *result = timeflow_capture_value(arena, capture, max_width, max_height,
                                         protocol_optional_bool(args, "pixels", false));
        protocol_set_unsigned(*result, arena, "lag", frame - capture->frame);
    }
    if (view->screens_lock != nullptr) {
        mutex_unlock(view->screens_lock);
    }
    if (*result == nullptr) {
        *result = value_new_object(arena);
        protocol_set_string(*result, arena, "kind", STR_LIT("none"));
        protocol_set_string(*result, arena, "reason",
                            count == 0 ? STR_LIT("sem capturas da janela")
                                       : STR_LIT("nenhuma captura ate este frame"));
    } else {
        protocol_set_string(*result, arena, "kind", STR_LIT("capture"));
    }
    protocol_set_unsigned(*result, arena, "tick", tick);
    /* the frame by the marker shown (the lag above counts the captures' marker) */
    protocol_set_unsigned(*result, arena, "frame",
                          view->info->capture_address == 0
                              ? frame
                              : timeflow_frame_at(view, timeflow_frame_ticks(server, view), tick));
    return true;
}

/* ------------------------------------------------------------------ changing the marker */

/* The info and captures the view reads, to change them (the view gives them read-only). */
static TfInfo *view_info(Server *server) {
    if (server->has_flow_file) {
        return &server->flow_file_info;
    }
    return server->has_flow_x64_recording ? &server->flow_x64_info : &server->flow_info;
}

/* Writes the open file again, through a ".part" beside it: a failure leaves it as it was. */
static bool save_over(Arena *arena, const TimeflowView *view, Error *error) {
    Str part = str_format(arena, "%.*s.part", STR_PRINT(view->file));
    if (!tf_file_save_with(part, view->info, view->recording, view->screens, error)) {
        FileProblem ignored;
        (void)file_delete(part, &ignored);
        return false;
    }
    return file_replace(part, view->file, error);
}

bool timeflow_set_frame(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    int exit_code;
    if (view.file.length == 0 && server->has_flow_x64
        && !process_has_exited(&server->flow_x64_process, &exit_code)) {
        error_set(error, "o programa ainda roda: o marcador de frame so muda depois de parar "
                         "(o gravador conta os frames pelo marcador compilado)");
        return false;
    }
    if (view.is_recording) {
        error_set(error, "a gravacao ainda cresce: pare antes de trocar o marcador de frame");
        return false;
    }
    Str file = protocol_optional_string(args, "file", (Str){ 0 });
    uint64_t address;
    if (file.length > 0) {
        int64_t line;
        if (!protocol_integer(args, "line", &line, error)
            || !timeflow_line_address(&view, arena, file, line, &address, error)) {
            return false;
        }
    } else if (!timeflow_code_address(&view, args, &address, error)) {
        return false;
    }
    bool wants_save = protocol_optional_bool(args, "save", false);

    /* the captures stay numbered by the marker they were taken with (kept aside the first
       time the marker changes); going back to it restores its numbering */
    TfInfo *info = view_info(server);
    if (view.screens_lock != nullptr) {
        mutex_lock(view.screens_lock);
    }
    if (info->capture_address == 0 && info->frame_address != 0) {
        info->capture_address = info->frame_address;
        info->capture_first_frame = info->first_frame;
    }
    if (address == info->capture_address) {
        info->first_frame = info->capture_first_frame;
        info->capture_address = 0;
        info->capture_first_frame = 0;
    } else {
        /* its first pass in the recording is frame 1: the program's own count when the
           recording starts with the program (base 0), else counted from what was kept */
        info->first_frame = 1;
    }
    info->frame_address = address;
    if (view.screens_lock != nullptr) {
        mutex_unlock(view.screens_lock);
    }
    const Vec *ticks = timeflow_frame_ticks(server, &view);
    bool is_saved = false;
    if (wants_save && view.file.length > 0) {
        if (!save_over(arena, &view, error)) {
            return false;
        }
        is_saved = true;
    }
    *result = timeflow_status_of(arena, &view);
    protocol_set_unsigned(*result, arena, "frames", ticks->count);
    if (is_saved) {
        protocol_set_string(*result, arena, "saved", view.file);
    } else {
        protocol_set_null(*result, arena, "saved");
    }
    return true;
}
