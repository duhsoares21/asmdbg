/*
 * base/compress.c — see compress.h.
 */
#include "base/compress.h"

/* The compression API exists from Windows 8 on. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#include <windows.h>

#include <compressapi.h>

#include "base/win32.h"

bool compress_fast(Arena *arena, const void *data, size_t size, Str *out, Error *error) {
    COMPRESSOR_HANDLE compressor;
    if (!CreateCompressor(COMPRESS_ALGORITHM_XPRESS, nullptr, &compressor)) {
        win32_error_from_last(error, "compressao indisponivel");
        return false;
    }
    /* XPRESS never grows a block by more than a little: room for the worst case. */
    size_t capacity = size + size / 8 + 1024;
    char *buffer = arena_alloc(arena, capacity);
    SIZE_T written = 0;
    bool is_ok = Compress(compressor, (void *)data, size, buffer, capacity, &written);
    if (!is_ok) {
        win32_error_from_last(error, "falha ao comprimir");
    }
    CloseCompressor(compressor);
    *out = (Str){ buffer, is_ok ? written : 0 };
    return is_ok;
}

bool compress_expand(Str block, void *out, size_t size, Error *error) {
    DECOMPRESSOR_HANDLE decompressor;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS, nullptr, &decompressor)) {
        win32_error_from_last(error, "descompressao indisponivel");
        return false;
    }
    SIZE_T written = 0;
    bool is_ok = Decompress(decompressor, (void *)block.data, block.length, out, size, &written);
    if (!is_ok) {
        win32_error_from_last(error, "bloco comprimido danificado");
    } else if (written != size) {
        error_set(error, "bloco comprimido com %zu bytes, esperados %zu", (size_t)written, size);
        is_ok = false;
    }
    CloseDecompressor(decompressor);
    return is_ok;
}
