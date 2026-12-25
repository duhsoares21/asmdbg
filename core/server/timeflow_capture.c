/*
 * server/timeflow_capture.c — the screen of a recorded x86-64 program (phase FX3b): the
 * thread that captures its window while it runs, the frame each tick belongs to, and the
 * capture shown at a tick. See timeflow.h and timeflow/screens.h.
 *
 * The images come from Windows as it composes the window (base/window_stream), at most 30 or
 * 60 a second, or, where that is not available, from PrintWindow (base/window_capture),
 * asked as often. Each is tagged with the last frame the program had painted when it arrived
 * (tfx_frame_painted_by): the image is of that frame or, in a fast program whose images wait
 * in a queue, of the one before (docs/timeflow/MEDICAO6.md). An image of the frame already
 * captured is dropped, so a program slower than the rate gets at most one per frame. The
 * captures are compressed (base/compress) into the server's TfScreens, whose budget is the
 * part of the ring the user gave to the screen.
 */
#include "server/timeflow.h"

#include <string.h>

#include "base/clock.h"
#include "base/compress.h"
#include "base/file.h"
#include "base/window_capture.h"
#include "base/window_stream.h"
#include "server/protocol.h"
#include "timeflow/replay.h"
#include "timeflow/tflow.h"

/* Looks for the window again at most this often while there is none. */
constexpr double FIND_PERIOD = 0.05;
/* The longest wait for an image: the thread looks at the program's end and at the stop request
   in between. */
constexpr double LONGEST_WAIT = 0.02;

typedef struct {
    Server *server;
    const TfxHeader *header;
    WindowCapture window;       /* the window, and its images by PrintWindow */
    WindowStream *stream;       /* nullptr: PrintWindow */
    bool can_stream;
    double period;
    double next;                /* when the next capture is due */
    double next_find;
    bool has_frame;
    uint64_t last_frame;        /* of the last capture kept */
    bool is_waiting;            /* the stream has an image, of `waiting_frame`, not read yet */
    uint64_t waiting_frame;
    double waiting_since;
} Capturer;

/* Whether a capture may be taken now, up to half a period early: the images of a program at
   the capture rate do not come at exact times, and the average stays at the rate. */
static bool take_turn(Capturer *capturer, double now) {
    if (now < capturer->next - capturer->period / 2) {
        return false;
    }
    double after = capturer->next + capturer->period;
    capturer->next = after > now ? after : now + capturer->period / 2;
    return true;
}

static void count_skipped(Server *server) {
    mutex_lock(&server->flow_x64_capture_lock);
    server->flow_x64_captures_skipped += 1;
    mutex_unlock(&server->flow_x64_capture_lock);
}

/* Compresses and keeps an image of `frame`, captured from `began` on (`pixels` nullptr: the
   capture failed). */
static void keep_image(Capturer *capturer, const uint8_t *pixels, int width, int height,
                       uint64_t frame, double began, double spent_reading) {
    Server *server = capturer->server;
    Arena scratch;
    arena_init(&scratch, 1u << 20);
    double start = clock_seconds();
    Str packed = { 0 };
    Error ignored;
    bool is_packed = pixels != nullptr
                     && compress_fast(&scratch, pixels, (size_t)width * (size_t)height * 4,
                                      &packed, &ignored);
    uint32_t milliseconds = (uint32_t)((began - server->flow_x64_started) * 1000.0);
    mutex_lock(&server->flow_x64_capture_lock);
    server->flow_x64_capture_seconds += spent_reading + clock_seconds() - start;
    if (is_packed) {
        (void)tf_screens_add(&server->flow_x64_screens, frame, milliseconds, (uint32_t)width,
                             (uint32_t)height, packed);
        server->flow_x64_captures_taken += 1;
        server->flow_x64_screen_bytes += packed.length;
        capturer->has_frame = true;
        capturer->last_frame = frame;
    } else {
        server->flow_x64_capture_failures += 1;
    }
    mutex_unlock(&server->flow_x64_capture_lock);
    arena_free(&scratch);
}

static void close_stream(Capturer *capturer) {
    if (capturer->stream != nullptr) {
        window_stream_close(capturer->stream);
        capturer->stream = nullptr;
    }
    capturer->is_waiting = false;
}

/* Finds the program's window when there is none, and starts its stream. */
static bool has_window(Capturer *capturer) {
    if (window_capture_is_alive(&capturer->window)) {
        return true;
    }
    close_stream(capturer);
    double now = clock_seconds();
    if (now < capturer->next_find) {
        return false;
    }
    capturer->next_find = now + FIND_PERIOD;
    if (!window_capture_find(&capturer->window,
                             process_id(&capturer->server->flow_x64_process))) {
        return false;
    }
    if (capturer->can_stream) {
        capturer->stream = window_stream_open(capturer->window.window);
        capturer->can_stream = capturer->stream != nullptr;
    }
    capturer->server->flow_x64_capture_streams = capturer->stream != nullptr;
    return true;
}

/* Keeps the newest image of the stream once its turn comes (or at the end, `is_last`). */
static void capture_from_stream(Capturer *capturer, bool is_last) {
    double turn = capturer->next - capturer->period / 2 - clock_seconds();
    double wait = is_last ? 0 : capturer->is_waiting && turn < LONGEST_WAIT ? turn : LONGEST_WAIT;
    uint64_t arrived;
    if (window_stream_wait(capturer->stream, wait, &arrived)) {
        capturer->is_waiting = true;
        capturer->waiting_frame = tfx_frame_painted_by(capturer->header, arrived);
        capturer->waiting_since = clock_seconds();
    }
    if (!capturer->is_waiting) {
        return;
    }
    if (capturer->has_frame && capturer->waiting_frame <= capturer->last_frame) {
        capturer->is_waiting = false;
        count_skipped(capturer->server);
        return;
    }
    if (!take_turn(capturer, clock_seconds()) && !is_last) {
        return;
    }
    capturer->is_waiting = false;
    double began = clock_seconds();
    WindowImage image;
    WindowStreamResult result = window_stream_read(capturer->stream, &image);
    double spent = clock_seconds() - began;
    if (result == WINDOW_STREAM_READ) {
        keep_image(capturer, image.pixels, image.width, image.height,
                   tfx_frame_painted_by(capturer->header, image.arrived),
                   capturer->waiting_since, spent);
    } else if (result == WINDOW_STREAM_LOST) {
        close_stream(capturer);
        capturer->can_stream = false;
        capturer->server->flow_x64_capture_streams = false;
    }
}

/* Asks the window for its image when it is time and the program painted a new frame.
   PrintWindow waits until the program's window thread answers, so a paused program is never
   asked. */
static void capture_by_asking(Capturer *capturer) {
    double now = clock_seconds();
    if (!take_turn(capturer, now)) {
        double wait = capturer->next - capturer->period / 2 - now;
        clock_sleep(wait < 0.002 ? wait : 0.002);
        return;
    }
    const TfxHeader *header = capturer->header;
    if (header->paused != 0) {
        return;
    }
    if (capturer->has_frame
        && tfx_frame_painted_by(header, clock_counter()) <= capturer->last_frame) {
        count_skipped(capturer->server);
        return;
    }
    WindowCapture *window = &capturer->window;
    double began = clock_seconds();
    bool is_grabbed = window_capture_grab(window);
    uint64_t frame = tfx_frame_painted_by(header, clock_counter());
    keep_image(capturer, is_grabbed ? window->pixels : nullptr, window->width, window->height,
               frame, began, clock_seconds() - began);
}

/* ASMDBG_TF_CAPTURE=printwindow leaves the stream out (the tests of the other way). */
static bool wants_stream(void) {
    Arena scratch;
    arena_init(&scratch, 256);
    Str value;
    bool is_off = process_environment_variable(&scratch, STR_LIT("ASMDBG_TF_CAPTURE"), &value)
                  && str_equal(value, STR_LIT("printwindow"));
    arena_free(&scratch);
    return !is_off;
}

static void capture_loop(void *argument) {
    Server *server = argument;
    window_capture_thread_setup();
    Capturer capturer = {
        .server = server,
        .header = server->flow_x64_ring.header,
        .can_stream = wants_stream(),
        .period = 1.0 / server->flow_x64_screen_rate,
        .next = clock_seconds(),
    };
    while (!server->flow_x64_capture_stop) {
        int exit_code;
        if (capturer.header->exited != 0
            || process_has_exited(&server->flow_x64_process, &exit_code)) {
            break;
        }
        if (!has_window(&capturer)) {
            clock_sleep(0.01);
        } else if (capturer.stream != nullptr) {
            capture_from_stream(&capturer, false);
        } else {
            capture_by_asking(&capturer);
        }
    }
    if (capturer.stream != nullptr) {
        capture_from_stream(&capturer, true);
    }
    close_stream(&capturer);
    window_capture_close(&capturer.window);
}

void timeflow_capture_start(Server *server, int rate, size_t budget) {
    tf_screens_init(&server->flow_x64_screens, budget);
    server->flow_x64_screen_rate = rate;
    server->flow_x64_captures_taken = 0;
    server->flow_x64_captures_skipped = 0;
    server->flow_x64_capture_failures = 0;
    server->flow_x64_capture_seconds = 0;
    server->flow_x64_capture_stop = false;
    server->flow_x64_capture_streams = false;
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

void timeflow_capture_stop_stream(Server *server) {
    if (server->flow_x64_capture_streams) {
        timeflow_capture_stop(server);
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
