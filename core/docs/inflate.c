/*
 * docs/inflate.c — a DEFLATE decoder written from RFC 1951.
 *
 * A DEFLATE stream is a series of blocks, each either stored (raw bytes), or compressed with
 * the fixed Huffman codes of the RFC, or compressed with codes the block describes first.
 * Compressed blocks hold literal bytes and (length, distance) pairs that copy bytes already
 * written. Huffman codes are canonical, so a code is fully described by the number of codes
 * of each length; decoding walks the lengths from short to long, as in Mark Adler's puff.c.
 * That is slower than a lookup table, but the documentation is decoded once per build and
 * the walk is easy to check against the RFC.
 */
#include "docs/inflate.h"

#include <string.h>

constexpr int MAX_CODE_BITS = 15;
constexpr int LITERAL_CODES = 288;      /* 0-255 bytes, 256 end of block, 257-287 lengths */
constexpr int DISTANCE_CODES = 30;
constexpr int CODE_LENGTH_CODES = 19;

typedef struct {
    const uint8_t *input;
    size_t input_size;
    size_t input_position;
    uint32_t bits;                      /* bits read but not used, lowest first */
    int bit_count;
    uint8_t *output;
    size_t output_size;
    size_t output_position;
    bool is_damaged;                    /* ran past the end of the input */
} Inflater;

/* A canonical Huffman code: how many codes have each length, and the symbols in code order. */
typedef struct {
    uint16_t count[MAX_CODE_BITS + 1];
    uint16_t symbol[LITERAL_CODES];
} Huffman;

/* RFC 1951, 3.2.5: base values and extra bits of the length and distance codes. */
static const uint16_t LENGTH_BASE[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
};
static const uint8_t LENGTH_EXTRA[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
static const uint16_t DISTANCE_BASE[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
};
static const uint8_t DISTANCE_EXTRA[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};

/* RFC 1951, 3.2.7: the order in which the code length code lengths are stored. */
static const uint8_t CODE_LENGTH_ORDER[CODE_LENGTH_CODES] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
};

/* The next `count` bits (up to 16), first bit lowest. Past the end of the input it reads
   zeros and marks the stream as damaged, so callers check once per block, not per bit. */
static uint32_t read_bits(Inflater *inflater, int count) {
    while (inflater->bit_count < count) {
        uint32_t byte = 0;
        if (inflater->input_position < inflater->input_size) {
            byte = inflater->input[inflater->input_position];
            inflater->input_position += 1;
        } else {
            inflater->is_damaged = true;
        }
        inflater->bits |= byte << inflater->bit_count;
        inflater->bit_count += 8;
    }
    uint32_t value = inflater->bits & ((1u << count) - 1);
    inflater->bits >>= count;
    inflater->bit_count -= count;
    return value;
}

/* Builds the code from the length of each symbol's code (0 = symbol unused). Fails when the
   lengths describe more codes than fit, which no valid stream does. */
static bool build_huffman(Huffman *huffman, const uint8_t *lengths, int symbol_count) {
    memset(huffman->count, 0, sizeof huffman->count);
    for (int symbol = 0; symbol < symbol_count; symbol++) {
        huffman->count[lengths[symbol]] += 1;
    }
    huffman->count[0] = 0;

    int codes_left = 1;
    for (int length = 1; length <= MAX_CODE_BITS; length++) {
        codes_left = codes_left * 2 - huffman->count[length];
        if (codes_left < 0) {
            return false;
        }
    }

    uint16_t offset[MAX_CODE_BITS + 1] = { 0 };
    for (int length = 1; length < MAX_CODE_BITS; length++) {
        offset[length + 1] = offset[length] + huffman->count[length];
    }
    for (int symbol = 0; symbol < symbol_count; symbol++) {
        if (lengths[symbol] != 0) {
            huffman->symbol[offset[lengths[symbol]]] = (uint16_t)symbol;
            offset[lengths[symbol]] += 1;
        }
    }
    return true;
}

/* Reads one symbol. Huffman codes are stored first bit highest, unlike everything else in
   DEFLATE, so the code is built one bit at a time. Returns -1 for a code that is not in the
   table. */
static int decode_symbol(Inflater *inflater, const Huffman *huffman) {
    int code = 0;
    int first = 0;                      /* first code of the current length */
    int index = 0;                      /* where the codes of the current length start */
    for (int length = 1; length <= MAX_CODE_BITS; length++) {
        code |= (int)read_bits(inflater, 1);
        int count = huffman->count[length];
        if (code - first < count) {
            return huffman->symbol[index + code - first];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static bool put_byte(Inflater *inflater, uint8_t byte) {
    if (inflater->output_position == inflater->output_size) {
        return false;
    }
    inflater->output[inflater->output_position] = byte;
    inflater->output_position += 1;
    return true;
}

static bool inflate_stored(Inflater *inflater, Error *error) {
    inflater->bits = 0;
    inflater->bit_count = 0;
    if (inflater->input_size - inflater->input_position < 4) {
        error_set(error, "damaged DEFLATE data: stored block cut short");
        return false;
    }
    const uint8_t *header = inflater->input + inflater->input_position;
    size_t length = header[0] | (size_t)header[1] << 8;
    size_t complement = header[2] | (size_t)header[3] << 8;
    inflater->input_position += 4;
    if (length != (~complement & 0xffff)) {
        error_set(error, "damaged DEFLATE data: stored block length");
        return false;
    }
    if (inflater->input_size - inflater->input_position < length) {
        error_set(error, "damaged DEFLATE data: stored block cut short");
        return false;
    }
    if (inflater->output_size - inflater->output_position < length) {
        error_set(error, "DEFLATE data larger than expected");
        return false;
    }
    memcpy(inflater->output + inflater->output_position,
           inflater->input + inflater->input_position, length);
    inflater->input_position += length;
    inflater->output_position += length;
    return true;
}

/* Copies `length` bytes from `distance` bytes back; the two ranges may overlap, which is how
   DEFLATE repeats a short pattern, so the copy goes byte by byte. */
static bool copy_match(Inflater *inflater, size_t length, size_t distance, Error *error) {
    if (distance > inflater->output_position) {
        error_set(error, "damaged DEFLATE data: distance too far back");
        return false;
    }
    if (inflater->output_size - inflater->output_position < length) {
        error_set(error, "DEFLATE data larger than expected");
        return false;
    }
    uint8_t *to = inflater->output + inflater->output_position;
    for (size_t i = 0; i < length; i++) {
        to[i] = to[(ptrdiff_t)i - (ptrdiff_t)distance];
    }
    inflater->output_position += length;
    return true;
}

static bool inflate_codes(Inflater *inflater, const Huffman *literals, const Huffman *distances,
                          Error *error) {
    for (;;) {
        int symbol = decode_symbol(inflater, literals);
        if (inflater->is_damaged || symbol < 0 || symbol > 285) {
            error_set(error, "damaged DEFLATE data: invalid literal/length code");
            return false;
        }
        if (symbol < 256) {
            if (!put_byte(inflater, (uint8_t)symbol)) {
                error_set(error, "DEFLATE data larger than expected");
                return false;
            }
            continue;
        }
        if (symbol == 256) {
            return true;
        }

        int length_code = symbol - 257;
        size_t length = LENGTH_BASE[length_code] + read_bits(inflater, LENGTH_EXTRA[length_code]);
        int distance_code = decode_symbol(inflater, distances);
        if (inflater->is_damaged || distance_code < 0 || distance_code >= DISTANCE_CODES) {
            error_set(error, "damaged DEFLATE data: invalid distance code");
            return false;
        }
        size_t distance = DISTANCE_BASE[distance_code]
                          + read_bits(inflater, DISTANCE_EXTRA[distance_code]);
        if (!copy_match(inflater, length, distance, error)) {
            return false;
        }
    }
}

static bool inflate_fixed(Inflater *inflater, Error *error) {
    /* RFC 1951, 3.2.6. */
    uint8_t lengths[LITERAL_CODES];
    memset(lengths, 8, 144);
    memset(lengths + 144, 9, 112);
    memset(lengths + 256, 7, 24);
    memset(lengths + 280, 8, 8);
    Huffman literals;
    build_huffman(&literals, lengths, LITERAL_CODES);

    memset(lengths, 5, DISTANCE_CODES);
    Huffman distances;
    build_huffman(&distances, lengths, DISTANCE_CODES);
    return inflate_codes(inflater, &literals, &distances, error);
}

/* Reads the code lengths of a dynamic block (RFC 1951, 3.2.7): they are themselves coded,
   with symbols 16-18 repeating the previous length or a run of zeros. */
static bool read_code_lengths(Inflater *inflater, uint8_t *lengths, int total, Error *error) {
    int code_length_count = (int)read_bits(inflater, 4) + 4;
    uint8_t code_length_lengths[CODE_LENGTH_CODES] = { 0 };
    for (int i = 0; i < code_length_count; i++) {
        code_length_lengths[CODE_LENGTH_ORDER[i]] = (uint8_t)read_bits(inflater, 3);
    }
    Huffman code_lengths;
    if (!build_huffman(&code_lengths, code_length_lengths, CODE_LENGTH_CODES)) {
        error_set(error, "damaged DEFLATE data: invalid code length code");
        return false;
    }

    int filled = 0;
    while (filled < total) {
        int symbol = decode_symbol(inflater, &code_lengths);
        if (inflater->is_damaged || symbol < 0) {
            error_set(error, "damaged DEFLATE data: invalid code length");
            return false;
        }
        if (symbol < 16) {
            lengths[filled] = (uint8_t)symbol;
            filled += 1;
            continue;
        }

        uint8_t repeated = 0;
        int times = 0;
        if (symbol == 16) {
            if (filled == 0) {
                error_set(error, "damaged DEFLATE data: repeat with no previous length");
                return false;
            }
            repeated = lengths[filled - 1];
            times = 3 + (int)read_bits(inflater, 2);
        } else if (symbol == 17) {
            times = 3 + (int)read_bits(inflater, 3);
        } else {
            times = 11 + (int)read_bits(inflater, 7);
        }
        if (filled + times > total) {
            error_set(error, "damaged DEFLATE data: too many code lengths");
            return false;
        }
        memset(lengths + filled, repeated, (size_t)times);
        filled += times;
    }
    return true;
}

static bool inflate_dynamic(Inflater *inflater, Error *error) {
    int literal_count = (int)read_bits(inflater, 5) + 257;
    int distance_count = (int)read_bits(inflater, 5) + 1;
    if (literal_count > 286 || distance_count > DISTANCE_CODES) {
        error_set(error, "damaged DEFLATE data: too many codes");
        return false;
    }

    uint8_t lengths[LITERAL_CODES + DISTANCE_CODES];
    if (!read_code_lengths(inflater, lengths, literal_count + distance_count, error)) {
        return false;
    }
    if (lengths[256] == 0) {
        error_set(error, "damaged DEFLATE data: block without an end code");
        return false;
    }

    Huffman literals;
    Huffman distances;
    if (!build_huffman(&literals, lengths, literal_count)
        || !build_huffman(&distances, lengths + literal_count, distance_count)) {
        error_set(error, "damaged DEFLATE data: invalid Huffman code");
        return false;
    }
    return inflate_codes(inflater, &literals, &distances, error);
}

bool docs_inflate(Str compressed, uint8_t *output, size_t output_size, Error *error) {
    Inflater inflater = {
        .input = (const uint8_t *)compressed.data,
        .input_size = compressed.length,
        .output = output,
        .output_size = output_size,
    };

    bool is_last = false;
    while (!is_last) {
        is_last = read_bits(&inflater, 1) == 1;
        uint32_t type = read_bits(&inflater, 2);
        if (inflater.is_damaged) {
            error_set(error, "damaged DEFLATE data: cut short");
            return false;
        }
        bool ok = false;
        if (type == 0) {
            ok = inflate_stored(&inflater, error);
        } else if (type == 1) {
            ok = inflate_fixed(&inflater, error);
        } else if (type == 2) {
            ok = inflate_dynamic(&inflater, error);
        } else {
            error_set(error, "damaged DEFLATE data: invalid block type");
        }
        if (!ok) {
            return false;
        }
    }

    if (inflater.output_position != output_size) {
        error_set(error, "DEFLATE data smaller than expected (%zu of %zu bytes)",
                  inflater.output_position, output_size);
        return false;
    }
    return true;
}
