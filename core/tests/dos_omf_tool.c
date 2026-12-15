/*
 * tests/dos_omf_tool.c — runs the C linker for tests/test_core_dos_omf.py, which does the
 * same with the Python linker and compares the output.
 *
 *     dos_omf_tool link OUTPUT.exe MAP|- OBJECT...   links; prints the result, one fact a line
 *     dos_omf_tool describe FILE                     the summary of an object or MZ program
 *
 * A failure prints "erro: " and the message, and exits with 1.
 */
#include <stdio.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "dos/mz.h"
#include "dos/omf.h"

static int fail(const Error *error) {
    printf("erro: %s\n", error->message);
    return 1;
}

static void print_link(const DosOmfLink *link) {
    for (size_t i = 0; i < link->segments.count; i++) {
        const DosOmfOutputSegment *segment = vec_at(&link->segments, i);
        printf("segment %.*s|%.*s|%d|%u|%llu|%llu|%d\n", STR_PRINT(segment->name),
               STR_PRINT(segment->class_name), segment->combine, segment->align,
               (unsigned long long)segment->start, (unsigned long long)segment->size,
               segment->use32);
    }
    for (size_t i = 0; i < link->contributions.count; i++) {
        const DosOmfContribution *contribution = vec_at(&link->contributions, i);
        printf("contribution %d|%.*s|%llu\n", contribution->module,
               STR_PRINT(contribution->segment), (unsigned long long)contribution->linear);
    }
    for (size_t i = 0; i < link->publics.count; i++) {
        const DosOmfSymbol *symbol = vec_at(&link->publics, i);
        printf("public %.*s|%llu|%lld\n", STR_PRINT(symbol->name),
               (unsigned long long)symbol->frame, (long long)symbol->offset);
    }
    printf("entry %llu %lld\n", (unsigned long long)link->entry_cs, (long long)link->entry_ip);
    printf("stack %llu %lld\n", (unsigned long long)link->stack_ss, (long long)link->stack_sp);
    for (size_t i = 0; i < link->relocations.count; i++) {
        const DosMzRelocation *relocation = vec_at(&link->relocations, i);
        printf("relocation %u %u\n", relocation->segment, relocation->offset);
    }
    printf("image %llu\n", (unsigned long long)link->image_size);
    for (size_t i = 0; i < link->warnings.count; i++) {
        printf("warning %.*s\n", STR_PRINT(*(Str *)vec_at(&link->warnings, i)));
    }
    for (size_t i = 0; i < link->groups.count; i++) {
        const DosOmfGroupFrame *group = vec_at(&link->groups, i);
        printf("group %.*s %llu\n", STR_PRINT(group->name), (unsigned long long)group->frame);
    }
}

static int describe(Arena *arena, Str path) {
    Error error;
    Str data;
    if (!file_read_all(arena, path, &data, &error)) {
        return fail(&error);
    }
    const uint8_t *bytes = (const uint8_t *)data.data;
    Str text;
    if (data.length >= 2 && (memcmp(bytes, "MZ", 2) == 0 || memcmp(bytes, "ZM", 2) == 0)) {
        if (!dos_mz_describe(arena, bytes, data.length, &text, &error)) {
            return fail(&error);
        }
    } else {
        DosOmfModule module;
        if (!dos_omf_read(arena, bytes, data.length, path, &module, &error)) {
            return fail(&error);
        }
        text = dos_omf_describe(arena, &module);
    }
    printf("%.*s\n", STR_PRINT(text));
    return 0;
}

int main(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, 1 << 20);
    int status = 2;
    if (argc == 3 && strcmp(argv[1], "describe") == 0) {
        status = describe(&arena, str_from_cstr(argv[2]));
    } else if (argc >= 5 && strcmp(argv[1], "link") == 0) {
        int count = argc - 4;
        Str *objects = arena_alloc(&arena, (size_t)count * sizeof *objects);
        for (int i = 0; i < count; i++) {
            objects[i] = str_from_cstr(argv[4 + i]);
        }
        Str map = strcmp(argv[3], "-") == 0 ? STR_LIT("") : str_from_cstr(argv[3]);
        DosOmfLink link;
        Error error;
        if (dos_omf_link_files(&arena, objects, count, str_from_cstr(argv[2]), map, &link,
                               &error)) {
            print_link(&link);
            status = 0;
        } else {
            status = fail(&error);
        }
    } else {
        fprintf(stderr, "uso: dos_omf_tool link SAIDA MAPA|- OBJ... | describe ARQUIVO\n");
    }
    fflush(stdout);
    arena_free(&arena);
    return status;
}
