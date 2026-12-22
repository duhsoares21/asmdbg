/*
 * base/compress.h — fast lossless compression of a block of bytes.
 *
 * The TimeFlow keeps the captures of a program's window (phase FX3b): 30 or 60 images a
 * second, each a few megabytes raw and mostly flat colour. They are compressed one by one
 * with the Windows compression API (cabinet.dll, XPRESS: the fastest of its algorithms),
 * which ships with Windows, so nothing is added to asmdbg. Every compressed block is
 * independent: one image can be read without the ones before it.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* Compresses `size` bytes of `data` into `arena`. */
[[nodiscard]] bool compress_fast(Arena *arena, const void *data, size_t size, Str *out,
                                 Error *error);

/* Expands a block made by compress_fast into `size` bytes at `out` (the original size,
   kept by the caller); fails when the block is damaged or does not give `size` bytes. */
[[nodiscard]] bool compress_expand(Str block, void *out, size_t size, Error *error);
