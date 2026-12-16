/*
 * nasm/reserved.c — the reserved word list. See reserved.h.
 */
#include "nasm/reserved.h"

#include <ctype.h>

static const char RESERVED[] = {
#embed "reserved.txt"
};

Str nasm_reserved_list(void) {
    return (Str){ RESERVED, sizeof RESERVED };
}

static bool equal_ignoring_case(Str word, Str listed) {
    if (word.length != listed.length) {
        return false;
    }
    for (size_t i = 0; i < word.length; i++) {
        if (tolower((unsigned char)word.data[i]) != listed.data[i]) {
            return false;
        }
    }
    return true;
}

bool nasm_is_reserved(Str word) {
    Str list = nasm_reserved_list();
    size_t start = 0;
    while (start < list.length) {
        size_t end = start;
        while (end < list.length && list.data[end] != '\n') {
            end += 1;
        }
        Str listed = str_trim(str_slice(list, start, end));
        if (listed.length > 0 && listed.data[0] != '#' && equal_ignoring_case(word, listed)) {
            return true;
        }
        start = end + 1;
    }
    return false;
}
