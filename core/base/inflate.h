/*
 * base/inflate.h — decompressing DEFLATE data (RFC 1951).
 *
 * The archives asmdbg downloads (documentation, toolchain) are zip files, whose entries are
 * almost all compressed with DEFLATE. The zip directory says how large each entry is once decompressed, so the output
 * buffer is allocated up front and the decoder only has to fill it.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/error.h"
#include "base/str.h"

/* Decompresses the raw DEFLATE stream `compressed` into `output`, which must come out exactly
   `output_size` bytes long. Fails on a damaged stream, or one whose size differs. */
[[nodiscard]] bool inflate_raw(Str compressed, uint8_t *output, size_t output_size,
                               Error *error);
