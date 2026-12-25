/*
 * tf_runtime.c — TimeFlow's recorder inside an instrumented x86-64 program (phase FX3a).
 *
 * This file is not part of asmdbg: asmdbg writes it, with x64_layout.h, into the project's
 * build-timeflow/ folder, compiles it with the toolchain's gcc and links it into the
 * instrumented build of the program. The instrumentation that timeflow/x64_instrument puts
 * into the program's code writes the records; this runtime only:
 *
 *   - starts before any of the program's code (a TLS callback, called by the loader when
 *     the process starts): takes the TEB slots the instrumentation uses, makes the shared
 *     memory and copies the image's writable memory into it (the base);
 *   - gives every other thread a small buffer of its own that is thrown away, so a thread
 *     that runs instrumented code never writes into the recording (only the main thread is
 *     recorded);
 *   - moves to the next chunk when a record reaches the guard page after the current one
 *     (vectored exception handler), keeping the base valid at the oldest record left;
 *   - counts frames and holds the program at the frame marker while asmdbg asks for a pause;
 *   - notes when each frame began and when it was last painted.
 *
 * It must not change what the program sees: no CRT (it runs before the CRT starts), no
 * change to the thread's last error in the hot paths, every register and flag kept by the
 * frame hook.
 */
#include <windows.h>
#include <intrin.h>
#include <stdint.h>

#include "x64_layout.h"

#define DISCARD_BYTES 65536u
#define DEFAULT_RING_MB 256u
#define HOLD_MS 10000u          /* longest wait at the end for asmdbg to open the memory */
#define MIN_CHUNK (64u * 1024u)

extern uint8_t __ImageBase[];   /* the start of the program's image (the linker's) */

typedef struct {
    TfxHeader *header;
    uint8_t *view;
    DWORD main_thread;
    uint32_t *block_rva;            /* basic blocks of the program, by RVA */
    uint32_t *block_count;          /* instructions in each */
    size_t blocks;
} Runtime;

static Runtime runtime;

/* ------------------------------------------------------------------ small helpers */

static uint64_t slot_value(int slot) {
    return __readgsqword(TFX_TEB_SLOTS + 8 * slot);
}

static void set_slot(int slot, uint64_t value) {
    __writegsqword(TFX_TEB_SLOTS + 8 * slot, value);
}

static void copy_bytes(void *to, const void *from, size_t size) {
    volatile uint8_t *out = to;
    const uint8_t *in = from;
    for (size_t i = 0; i < size; i++) {
        out[i] = in[i];
    }
}

static uint64_t round_up(uint64_t value, uint64_t unit) {
    return (value + unit - 1) / unit * unit;
}

static uint8_t *chunk_start(uint64_t chunk) {
    TfxHeader *header = runtime.header;
    return runtime.view + header->chunk_offset
           + chunk * (header->chunk_size + TFX_GUARD_BYTES);
}

static IMAGE_SECTION_HEADER *image_sections(unsigned *count) {
    uint8_t *image = __ImageBase;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(image + ((IMAGE_DOS_HEADER *)image)->e_lfanew);
    *count = nt->FileHeader.NumberOfSections;
    return IMAGE_FIRST_SECTION(nt);
}

static uint32_t read_u32(const uint8_t *at) {
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16
           | (uint32_t)at[3] << 24;
}

static uint64_t read_u64(const uint8_t *at) {
    return (uint64_t)read_u32(at) | (uint64_t)read_u32(at + 4) << 32;
}

/* Bytes a record takes, from its first u32. */
static uint64_t record_bytes(uint32_t word) {
    if (word < TFX_WRITE) {
        return 4;
    }
    if ((word & TFX_KIND_MASK) == TFX_FILL) {
        return 28;
    }
    uint64_t size = word & TFX_SIZE_MASK;
    uint64_t padded = (size + 3) / 4 * 4;
    return 12 + (padded < 4 ? 4 : padded);
}

/* ------------------------------------------------------------------ the program's blocks */

static void sort_blocks(void) {
    /* Shell sort: no CRT here, and a few thousand blocks. */
    size_t n = runtime.blocks;
    for (size_t gap = n / 2; gap > 0; gap /= 2) {
        for (size_t i = gap; i < n; i++) {
            uint32_t rva = runtime.block_rva[i];
            uint32_t count = runtime.block_count[i];
            size_t j = i;
            while (j >= gap && runtime.block_rva[j - gap] > rva) {
                runtime.block_rva[j] = runtime.block_rva[j - gap];
                runtime.block_count[j] = runtime.block_count[j - gap];
                j -= gap;
            }
            runtime.block_rva[j] = rva;
            runtime.block_count[j] = count;
        }
    }
}

/* Reads the instruction counts of the blocks from the .tfmap section. */
static void load_blocks(void) {
    unsigned count;
    IMAGE_SECTION_HEADER *sections = image_sections(&count);
    const uint8_t *map = nullptr;
    uint64_t size = 0;
    static const char name[8] = ".tfmap";
    for (unsigned i = 0; i < count; i++) {
        bool same = true;
        for (int c = 0; c < 8; c++) {
            same = same && sections[i].Name[c] == (BYTE)name[c];
        }
        if (same) {
            map = __ImageBase + sections[i].VirtualAddress;
            size = sections[i].Misc.VirtualSize;
        }
    }
    if (map == nullptr) {
        return;
    }
    /* First pass counts the blocks, the second fills them in. */
    for (int pass = 0; pass < 2; pass++) {
        size_t blocks = 0;
        for (uint64_t at = 0; at + 20 <= size;) {
            if (read_u32(map + at) != TFX_MAP_MAGIC) {
                at += 4;
                continue;
            }
            uint64_t part = read_u32(map + at + 4);
            uint32_t files = read_u32(map + at + 8);
            uint32_t instructions = read_u32(map + at + 12);
            uint64_t p = at + 20;
            for (uint32_t f = 0; f < files; f++) {
                p += 4 + round_up(read_u32(map + p), 4);
            }
            for (uint32_t k = 0; k < instructions; k++) {
                const uint8_t *entry = map + p + 16 * (uint64_t)k;
                if ((read_u32(entry + 12) & TFX_INSTRUCTION_BLOCK) == 0) {
                    if (pass == 1 && blocks > 0) {
                        runtime.block_count[blocks - 1] += 1;
                    }
                    continue;
                }
                if (pass == 1) {
                    runtime.block_rva[blocks] = read_u32(entry);
                    runtime.block_count[blocks] = 1;
                }
                blocks += 1;
            }
            at += part < 20 ? 20 : round_up(part, 4);
        }
        if (pass == 0) {
            HANDLE heap = GetProcessHeap();
            runtime.block_rva = HeapAlloc(heap, 0, (blocks + 1) * sizeof(uint32_t));
            runtime.block_count = HeapAlloc(heap, 0, (blocks + 1) * sizeof(uint32_t));
            if (runtime.block_rva == nullptr || runtime.block_count == nullptr) {
                return;
            }
        }
        runtime.blocks = blocks;
    }
    sort_blocks();
}

static uint64_t block_instructions(uint32_t rva) {
    size_t low = 0;
    size_t high = runtime.blocks;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (runtime.block_rva[middle] < rva) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low < runtime.blocks && runtime.block_rva[low] == rva ? runtime.block_count[low] : 0;
}

/* ------------------------------------------------------------------ chunks */

static uint64_t ticks_in(const uint8_t *records, uint64_t used) {
    uint64_t ticks = 0;
    for (uint64_t at = 0; at + 4 <= used;) {
        uint32_t word = read_u32(records + at);
        if (word < TFX_WRITE) {
            ticks += block_instructions(word);
        }
        at += record_bytes(word);
    }
    return ticks;
}

/* Copies the part of [address, address + size) the base covers, `size` bytes of `pattern`
   repeated (a write is a pattern of its own size). */
static void put_in_base(uint64_t address, const uint8_t *pattern, uint64_t element,
                        uint64_t size) {
    TfxHeader *header = runtime.header;
    uint64_t start = header->base_address;
    uint64_t end = start + header->base_size;
    uint64_t from = address < start ? start : address;
    uint64_t to = address + size > end ? end : address + size;
    uint8_t *base = runtime.view + header->base_offset;
    for (uint64_t a = from; a < to; a++) {
        base[a - start] = pattern[(a - address) % element];
    }
}

/* Applies the writes of a chunk that is about to be written over to the base. */
static void apply_to_base(const uint8_t *records, uint64_t used) {
    for (uint64_t at = 0; at + 4 <= used;) {
        uint32_t word = read_u32(records + at);
        uint64_t bytes = record_bytes(word);
        if (at + bytes > used) {
            break;
        }
        if ((word & TFX_KIND_MASK) == TFX_WRITE) {
            uint64_t size = word & TFX_SIZE_MASK;
            put_in_base(read_u64(records + at + 4), records + at + 12, size, size);
        } else if ((word & TFX_KIND_MASK) == TFX_FILL) {
            uint64_t element = word & TFX_SIZE_MASK;
            uint8_t pattern[8];
            copy_bytes(pattern, records + at + 20, 8);
            if (element >= 1 && element <= 8) {
                put_in_base(read_u64(records + at + 4), pattern, element,
                            read_u64(records + at + 12) * element);
            }
        }
        at += bytes;
    }
}

/* The current chunk is full at `used` bytes: starts the next one and returns it. */
static uint8_t *next_chunk(uint64_t used) {
    TfxHeader *header = runtime.header;
    uint64_t current = header->current;
    header->chunks[current].used = used;
    uint64_t ticks = header->chunks[current].ticks + ticks_in(chunk_start(current), used);
    uint64_t next = (current + 1) % header->chunk_count;
    if (header->chunks[next].sequence != 0) {
        apply_to_base(chunk_start(next), header->chunks[next].used);
        uint64_t oldest = (next + 1) % header->chunk_count;
        header->base_tick = oldest == current ? header->chunks[current].ticks
                                              : header->chunks[oldest].ticks;
    }
    header->chunks[next].used = 0;
    header->chunks[next].frames = header->frames;
    header->chunks[next].ticks = ticks;
    header->sequence += 1;
    header->chunks[next].sequence = header->sequence;
    header->current = next;
    return chunk_start(next);
}

static LONG CALLBACK on_exception(EXCEPTION_POINTERS *exception) {
    EXCEPTION_RECORD *record = exception->ExceptionRecord;
    if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record->NumberParameters < 2) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    uint8_t *fault = (uint8_t *)record->ExceptionInformation[1];
    bool is_ring = runtime.header != nullptr && GetCurrentThreadId() == runtime.main_thread;
    uint8_t *start = is_ring ? chunk_start(runtime.header->current)
                             : (uint8_t *)slot_value(TFX_SLOT_DISCARD);
    if (start == nullptr) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    uint8_t *end = start + (is_ring ? runtime.header->chunk_size : DISCARD_BYTES);
    if (fault < end || fault >= end + TFX_GUARD_BYTES) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    /* The register holding the record's start: Rax..R15 follow each other in CONTEXT. */
    DWORD64 *registers = &exception->ContextRecord->Rax;
    int which = -1;
    for (int i = 0; i < 16; i++) {
        uint8_t *value = (uint8_t *)registers[i];
        if (i != 4 && value >= end - 32 && value <= end) {
            which = i;
            break;
        }
    }
    if (which < 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    uint8_t *partial = (uint8_t *)registers[which];
    uint64_t kept = (uint64_t)(end - partial);
    uint8_t bytes[32];
    copy_bytes(bytes, partial, kept);
    uint8_t *next;
    if (is_ring) {
        runtime.header->switching = 1;
        MemoryBarrier();
        next = next_chunk((uint64_t)(partial - start));
    } else {
        next = start;
        if (runtime.header != nullptr) {
            runtime.header->lost += 1;
        }
    }
    copy_bytes(next, bytes, kept);
    registers[which] = (DWORD64)next;
    if (is_ring) {
        MemoryBarrier();
        runtime.header->switching = 0;
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

/* ------------------------------------------------------------------ starting */

static uint8_t *new_discard_buffer(void) {
    uint8_t *buffer = VirtualAlloc(nullptr, DISCARD_BYTES + TFX_GUARD_BYTES,
                                   MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (buffer != nullptr) {
        DWORD old;
        VirtualProtect(buffer + DISCARD_BYTES, TFX_GUARD_BYTES, PAGE_NOACCESS, &old);
    }
    return buffer;
}

static void use_discard_buffer(void) {
    uint8_t *buffer = new_discard_buffer();
    set_slot(TFX_SLOT_DISCARD, (uint64_t)buffer);
    set_slot(TFX_SLOT_POINTER, (uint64_t)buffer);
}

/* Takes the TLS indexes TFX_SLOT_POINTER..TFX_SLOT_DISCARD (TlsAlloc gives the lowest free
   one, so the ones below are taken and given back). */
static bool take_slots(void) {
    DWORD others[64];
    int other_count = 0;
    int taken = 0;
    while (taken < 4) {
        DWORD index = TlsAlloc();
        if (index == TLS_OUT_OF_INDEXES) {
            break;
        }
        if (index >= TFX_SLOT_POINTER && index <= TFX_SLOT_DISCARD) {
            taken += 1;
        } else if (index < TFX_SLOT_POINTER && other_count < 64) {
            others[other_count++] = index;
        } else {
            TlsFree(index);
            break;
        }
    }
    for (int i = 0; i < other_count; i++) {
        TlsFree(others[i]);
    }
    return taken == 4;
}

static uint64_t parse_number(const char *text) {
    uint64_t value = 0;
    for (; *text >= '0' && *text <= '9'; text++) {
        value = value * 10 + (uint64_t)(*text - '0');
    }
    return value;
}

static void default_name(char *name, size_t capacity, DWORD process_id) {
    static const char prefix[] = "Local\\asmdbg-timeflow-";
    size_t length = 0;
    for (; prefix[length] != 0 && length + 1 < capacity; length++) {
        name[length] = prefix[length];
    }
    char digits[16];
    int count = 0;
    do {
        digits[count++] = (char)('0' + process_id % 10);
        process_id /= 10;
    } while (process_id > 0);
    while (count > 0 && length + 1 < capacity) {
        name[length++] = digits[--count];
    }
    name[length] = 0;
}

/* The image's writable memory: from the first writable section to the end of the last. */
static void writable_span(uint64_t *start, uint64_t *size) {
    unsigned count;
    IMAGE_SECTION_HEADER *sections = image_sections(&count);
    uint64_t low = UINT64_MAX;
    uint64_t high = 0;
    for (unsigned i = 0; i < count; i++) {
        if ((sections[i].Characteristics & IMAGE_SCN_MEM_WRITE) == 0) {
            continue;
        }
        uint64_t from = sections[i].VirtualAddress;
        uint64_t to = from + round_up(sections[i].Misc.VirtualSize, 4096);
        low = from < low ? from : low;
        high = to > high ? to : high;
    }
    if (high == 0) {
        low = high = 0;
    }
    *start = (uint64_t)__ImageBase + low;
    *size = high - low;
}

static void start_recording(void) {
    runtime.main_thread = GetCurrentThreadId();
    DWORD process_id = GetCurrentProcessId();
    char name[160];
    DWORD length = GetEnvironmentVariableA("ASMDBG_TF_NAME", name, sizeof name);
    if (length == 0 || length >= sizeof name) {
        default_name(name, sizeof name, process_id);
    }
    uint64_t megabytes = DEFAULT_RING_MB;
    char number[32];
    length = GetEnvironmentVariableA("ASMDBG_TF_RING_MB", number, sizeof number);
    if (length > 0 && length < sizeof number) {
        megabytes = parse_number(number);
    }
    megabytes = megabytes < 1 ? 1 : megabytes > 4096 ? 4096 : megabytes;
    uint64_t ring = megabytes << 20;
    uint64_t chunk_size = round_up(ring / 64, MIN_CHUNK);
    uint64_t chunk_count = ring / chunk_size;
    chunk_count = chunk_count < 2 ? 2 : chunk_count > TFX_MAX_CHUNKS ? TFX_MAX_CHUNKS : chunk_count;

    uint64_t base_address;
    uint64_t base_size;
    writable_span(&base_address, &base_size);
    uint64_t base_bytes = round_up(base_size, 4096);
    uint64_t chunk_offset = TFX_HEADER_BYTES + base_bytes;
    uint64_t total = chunk_offset + chunk_count * (chunk_size + TFX_GUARD_BYTES);

    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                        (DWORD)(total >> 32), (DWORD)total, name);
    uint8_t *view = mapping == nullptr
                        ? nullptr
                        : MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, (SIZE_T)total);
    if (view == nullptr) {
        use_discard_buffer();
        return;
    }
    TfxHeader *header = (TfxHeader *)view;
    header->version = TFX_VERSION;
    header->view = (uint64_t)view;
    header->image_base = (uint64_t)__ImageBase;
    header->base_address = base_address;
    header->base_size = base_size;
    header->base_offset = TFX_HEADER_BYTES;
    header->chunk_offset = chunk_offset;
    header->chunk_size = chunk_size;
    header->chunk_count = (uint32_t)chunk_count;
    header->main_thread = runtime.main_thread;
    header->process_id = process_id;
    header->own_address = (uint64_t)(uintptr_t)&runtime;
    header->own_size = sizeof runtime;
    copy_bytes(view + TFX_HEADER_BYTES, (const void *)base_address, base_size);
    runtime.view = view;
    runtime.header = header;
    for (uint64_t chunk = 0; chunk < chunk_count; chunk++) {
        DWORD old;
        VirtualProtect(chunk_start(chunk) + chunk_size, TFX_GUARD_BYTES, PAGE_NOACCESS, &old);
    }
    if (!take_slots()) {
        header->error = TFX_ERROR_SLOTS;
        header->magic = TFX_MAGIC;
        TerminateProcess(GetCurrentProcess(), 0x7446);
    }
    load_blocks();
    AddVectoredExceptionHandler(1, on_exception);
    header->chunks[0].sequence = 1;
    header->sequence = 1;
    header->current = 0;
    header->position = (uint64_t)chunk_start(0);
    set_slot(TFX_SLOT_DISCARD, 0);
    set_slot(TFX_SLOT_POINTER, (uint64_t)chunk_start(0));
    MemoryBarrier();
    header->magic = TFX_MAGIC;
}

/* With ASMDBG_TF_HOLD set (asmdbg started the program), the end waits until asmdbg has
   opened the shared memory, which then outlives the process: a program that ends at once
   would otherwise take its recording with it. */
static void wait_for_reader(void) {
    char value[8];
    DWORD length = GetEnvironmentVariableA("ASMDBG_TF_HOLD", value, sizeof value);
    if (length == 0 || length >= sizeof value) {
        return;
    }
    ULONGLONG until = GetTickCount64() + HOLD_MS;
    while (!runtime.header->attached && GetTickCount64() < until) {
        Sleep(1);
    }
}

static void NTAPI on_tls(PVOID module, DWORD reason, PVOID reserved) {
    (void)module;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        start_recording();
    } else if (reason == DLL_THREAD_ATTACH) {
        use_discard_buffer();
    } else if (reason == DLL_PROCESS_DETACH && runtime.header != nullptr
               && GetCurrentThreadId() == runtime.main_thread) {
        runtime.header->position = slot_value(TFX_SLOT_POINTER);
        MemoryBarrier();
        runtime.header->exited = 1;
        wait_for_reader();
    }
}

/* The loader calls the callbacks of .CRT$XL? (mingw's tlssup makes the TLS directory). */
extern const IMAGE_TLS_DIRECTORY64 _tls_used;
__attribute__((used)) static const void *const need_tls_directory = &_tls_used;
__attribute__((section(".CRT$XLB"), used)) const PIMAGE_TLS_CALLBACK tf_tls_callback = on_tls;

/* ------------------------------------------------------------------ the frame marker */

/* Notes that `frame` is at the point of `moments` now. */
static void note_moment(TfxMoments *moments, uint64_t frame) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    uint64_t count = moments->count;
    if (count > 0 && moments->frame[(count - 1) % TFX_MOMENTS] == frame) {
        moments->time[(count - 1) % TFX_MOMENTS] = (uint64_t)now.QuadPart;
        return;
    }
    moments->frame[count % TFX_MOMENTS] = frame;
    moments->time[count % TFX_MOMENTS] = (uint64_t)now.QuadPart;
    MemoryBarrier();
    moments->count = count + 1;
}

/* Called by __tf_painted (below) after each call that shows or paints. */
__attribute__((used)) void tf_window_painted(void) {
    TfxHeader *header = runtime.header;
    if (header != nullptr && GetCurrentThreadId() == runtime.main_thread) {
        note_moment(&header->painted, header->frames);
    }
}

/* Called by __tf_frame (below) each time the program passes the frame marker. */
__attribute__((used)) void tf_frame_reached(void) {
    TfxHeader *header = runtime.header;
    if (header == nullptr || GetCurrentThreadId() != runtime.main_thread) {
        return;
    }
    note_moment(&header->began, header->frames + 1);
    header->frames += 1;
    header->position = slot_value(TFX_SLOT_POINTER);
    if (header->pause_request) {
        MemoryBarrier();
        header->paused = 1;
        while (header->pause_request) {
            Sleep(1);
        }
        header->paused = 0;
    }
}

/* The instrumentation calls these at the frame marker and after a painting call: every
   register and the flags are kept; the stack may be at any alignment. */
#define TF_HOOK(name, function)                                   \
    __asm__(".text\n"                                             \
            ".globl " name "\n"                                   \
            name ":\n"                                            \
            "    pushfq\n"                                        \
            "    cld\n"                                           \
            "    pushq %rax\n"                                    \
            "    pushq %rcx\n"                                    \
            "    pushq %rdx\n"                                    \
            "    pushq %r8\n"                                     \
            "    pushq %r9\n"                                     \
            "    pushq %r10\n"                                    \
            "    pushq %r11\n"                                    \
            "    pushq %rbp\n"                                    \
            "    movq %rsp, %rbp\n"                               \
            "    andq $-16, %rsp\n"                               \
            "    subq $128, %rsp\n"                               \
            "    movdqu %xmm0, 32(%rsp)\n"                        \
            "    movdqu %xmm1, 48(%rsp)\n"                        \
            "    movdqu %xmm2, 64(%rsp)\n"                        \
            "    movdqu %xmm3, 80(%rsp)\n"                        \
            "    movdqu %xmm4, 96(%rsp)\n"                        \
            "    movdqu %xmm5, 112(%rsp)\n"                       \
            "    call " function "\n"                             \
            "    movdqu 32(%rsp), %xmm0\n"                        \
            "    movdqu 48(%rsp), %xmm1\n"                        \
            "    movdqu 64(%rsp), %xmm2\n"                        \
            "    movdqu 80(%rsp), %xmm3\n"                        \
            "    movdqu 96(%rsp), %xmm4\n"                        \
            "    movdqu 112(%rsp), %xmm5\n"                       \
            "    movq %rbp, %rsp\n"                               \
            "    popq %rbp\n"                                     \
            "    popq %r11\n"                                     \
            "    popq %r10\n"                                     \
            "    popq %r9\n"                                      \
            "    popq %r8\n"                                      \
            "    popq %rdx\n"                                     \
            "    popq %rcx\n"                                     \
            "    popq %rax\n"                                     \
            "    popfq\n"                                         \
            "    ret\n")

TF_HOOK("__tf_frame", "tf_frame_reached");
TF_HOOK("__tf_painted", "tf_window_painted");
