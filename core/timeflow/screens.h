/*
 * timeflow/screens.h — the captures of a recorded program's window (phase FX3b).
 *
 * While an x86-64 program records, asmdbg captures its window 30 or 60 times a second from
 * outside the process (base/window_capture) and keeps each image compressed here, tagged
 * with the frame that was running when the capture began (the count of passes through the
 * frame marker, as the program's recorder publishes it). A capture is only kept when a new
 * frame began since the previous one, so a program slower than the capture rate has at most
 * one capture per frame, and one faster than it shows, between two captures, the nearest
 * earlier capture (the screen of tick t is the last capture whose frame is at or before the
 * frame of t; the difference is the lag the window shows).
 *
 * The store has a byte budget: images go into slabs of a few megabytes, and when the budget
 * is used up the oldest slab is dropped with its captures, as the recording's ring drops
 * its oldest records.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    uint64_t frame;             /* the frame running when it was taken */
    uint32_t milliseconds;      /* since the recording started */
    uint32_t width;
    uint32_t height;            /* BGRA, top row first */
    uint64_t slab;              /* which slab holds its bytes */
    Str data;                   /* compressed (base/compress) */
} TfCapture;

typedef struct {
    Arena arena;
    size_t used;
    uint64_t number;
} TfSlab;

typedef struct {
    Arena arena;                /* the two lists below */
    size_t budget;              /* bytes of images kept at most */
    size_t used;
    Vec slabs;                  /* TfSlab, oldest first, from first_slab */
    size_t first_slab;
    uint64_t next_slab;
    Vec captures;               /* TfCapture by frame, from first_capture */
    size_t first_capture;
    uint64_t dropped;           /* captures dropped for the budget */
} TfScreens;

void tf_screens_init(TfScreens *screens, size_t budget);
void tf_screens_free(TfScreens *screens);

/* Keeps a capture (its compressed bytes are copied). Its frame must not be before the last
   one kept; one larger than the whole budget is refused (false). */
bool tf_screens_add(TfScreens *screens, uint64_t frame, uint32_t milliseconds, uint32_t width,
                    uint32_t height, Str data);

size_t tf_screens_count(const TfScreens *screens);

/* The i-th capture kept, oldest first. */
const TfCapture *tf_screens_at(const TfScreens *screens, size_t index);

/* The last capture whose frame is at or before `frame`, or nullptr. */
const TfCapture *tf_screens_find(const TfScreens *screens, uint64_t frame);

/* The newest capture, or nullptr. */
const TfCapture *tf_screens_last(const TfScreens *screens);
