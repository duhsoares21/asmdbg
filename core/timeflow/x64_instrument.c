/*
 * timeflow/x64_instrument.c — see x64_instrument.h.
 *
 * Added code, with P the record pointer register and A the address/value register (two
 * general registers the instruction's address does not use) and the TEB slots of
 * timeflow/x64_layout.h:
 *
 *     block   mov [gs:SAVE_A], rax / mov rax, [gs:POINTER] / mov dword [rax], LABEL wrt
 *             ..imagebase / lea rax, [rax + 4] / mov [gs:POINTER], rax / mov rax, [gs:SAVE_A]
 *     write   save P and A / mov P, [gs:POINTER] / mov dword [P], TFX_WRITE | size /
 *             lea A, [address] / mov [P + 4], A / per 8, 4, 2 or 1 bytes of the value:
 *             (lea A, [address] again) mov A, [A + offset] / mov [P + 12 + offset], A /
 *             lea P, [P + length] / mov [gs:POINTER], P / restore A and P
 *     fill    the same with rdx as P: rdi, rcx (or 1) and rax stored as they are
 */
#include "timeflow/x64_instrument.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "nasm/parser.h"
#include "nasm/text.h"
#include "timeflow/x64_layout.h"

/* ------------------------------------------------------------------ registers */

static const char *const GPR64[16] = {
    "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
    "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
};
static const char *const GPR32[16] = {
    "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi",
    "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d",
};
/* The order scratch registers are tried in (never rsp or rbp). */
static const int SCRATCH_ORDER[14] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

enum { RAX = 0, RCX = 1, RDX = 2, RSP = 4, RBP = 5, RDI = 7 };

static int gpr_index(const NasmRegister *reg) {
    if (reg == nullptr || reg->bank != NASM_BANK_GPR) {
        return -1;
    }
    for (int i = 0; i < 16; i++) {
        if (strcmp(reg->family, GPR64[i]) == 0) {
            return i;
        }
    }
    return -1;
}

/* The first two registers of SCRATCH_ORDER not in `used` (bit per register). */
static void pick_scratch(unsigned used, int *pointer, int *address) {
    *pointer = -1;
    *address = -1;
    for (size_t i = 0; i < sizeof SCRATCH_ORDER / sizeof SCRATCH_ORDER[0]; i++) {
        int reg = SCRATCH_ORDER[i];
        if ((used & (1u << reg)) != 0) {
            continue;
        }
        if (*pointer < 0) {
            *pointer = reg;
        } else {
            *address = reg;
            return;
        }
    }
}

/* ------------------------------------------------------------------ instructions */

static bool in_list(Str word, const char *const *list) {
    for (size_t i = 0; list[i] != nullptr; i++) {
        if (str_equal(word, str_from_cstr(list[i]))) {
            return true;
        }
    }
    return false;
}

/* Instructions whose first operand, when it is memory, is written. */
static const char *const WRITES_FIRST[] = {
    "mov", "add", "adc", "sub", "sbb", "and", "or", "xor", "inc", "dec", "neg", "not",
    "shl", "shr", "sal", "sar", "rol", "ror", "rcl", "rcr", "shld", "shrd", "btc", "btr",
    "bts", "pop", "movbe", "movnti",
    "movss", "movsd", "movaps", "movups", "movapd", "movupd", "movdqa", "movdqu", "movq",
    "movd", "movlps", "movhps", "movlpd", "movhpd", "movntps", "movntpd", "movntdq", "movntq",
    "extractps", "pextrb", "pextrw", "pextrd", "pextrq", "stmxcsr",
    "vmovss", "vmovsd", "vmovaps", "vmovups", "vmovapd", "vmovupd", "vmovdqa", "vmovdqu",
    "vmovq", "vmovd", "vmovlps", "vmovhps", "vmovlpd", "vmovhpd", "vmovntps", "vmovntpd",
    "vmovntdq", "vextractps", "vpextrb", "vpextrw", "vpextrd", "vpextrq", "vextractf128",
    "vextracti128", "vstmxcsr", "vcvtps2ph",
    "fst", "fstp", "fist", "fistp", "fisttp", "fbstp", "fnstsw", "fstsw", "fnstcw", "fstcw",
    nullptr,
};

/* Instructions that read a memory first operand without writing it. */
static const char *const READS_ONLY[] = {
    "cmp", "test", "bt", "push", "call", "jmp", "nop", "prefetch", "prefetcht0",
    "prefetcht1", "prefetcht2", "prefetchnta", "prefetchw", "clflush", "clflushopt", "invlpg",
    "ucomiss", "ucomisd", "comiss", "comisd", "vucomiss", "vucomisd", "vcomiss", "vcomisd",
    "ptest", "vptest", "fld", "fild", "fbld", "fldcw", "fldenv", "frstor", "fxrstor", "ldmxcsr",
    "vldmxcsr", "fadd", "fsub", "fsubr", "fmul", "fdiv", "fdivr", "fcom", "fcomp", "ficom",
    "ficomp", "fiadd", "fisub", "fisubr", "fimul", "fidiv", "fidivr", "lgdt", "lidt", "verr",
    "verw", "lea",
    nullptr,
};

/* Sizes that come from the instruction, not from a size keyword or a register. */
typedef struct {
    const char *word;
    int size;
} KnownSize;

static const KnownSize KNOWN_SIZES[] = {
    { "movss", 4 }, { "vmovss", 4 }, { "extractps", 4 }, { "vextractps", 4 },
    { "pextrd", 4 }, { "vpextrd", 4 }, { "movd", 4 }, { "vmovd", 4 }, { "stmxcsr", 4 },
    { "vstmxcsr", 4 }, { "movsd", 8 }, { "vmovsd", 8 }, { "movq", 8 }, { "vmovq", 8 },
    { "movlps", 8 }, { "movhps", 8 }, { "movlpd", 8 }, { "movhpd", 8 }, { "vmovlps", 8 },
    { "vmovhps", 8 }, { "vmovlpd", 8 }, { "vmovhpd", 8 }, { "pextrq", 8 }, { "vpextrq", 8 },
    { "movntq", 8 }, { "pextrw", 2 }, { "vpextrw", 2 }, { "fnstsw", 2 }, { "fstsw", 2 },
    { "fnstcw", 2 }, { "fstcw", 2 }, { "pextrb", 1 }, { "vpextrb", 1 },
    { "vextractf128", 16 }, { "vextracti128", 16 }, { "pop", 8 },
};

static bool is_set_cc(Str word) {
    return word.length >= 4 && word.length <= 6 && str_starts_with(word, STR_LIT("set"));
}

static bool is_jump(Str word) {
    static const char *const LOOPS[] = { "loop", "loope", "loopne", "loopz", "loopnz", nullptr };
    return (word.length >= 2 && word.data[0] == 'j') || in_list(word, LOOPS);
}

static bool ends_block(Str word) {
    static const char *const ENDERS[] = {
        "call", "ret", "retn", "retf", "iret", "iretd", "iretq", "loop", "loope", "loopne",
        "loopz", "loopnz", "ud2", "hlt", "int", "int3", "syscall", nullptr,
    };
    return (word.length >= 2 && word.data[0] == 'j') || in_list(word, ENDERS);
}

typedef enum : uint8_t {
    STORE_NONE,
    STORE_WRITE,                /* a write record after it */
    STORE_FILL,                 /* a fill record before it */
    STORE_STACK,
    STORE_UNSEEN,
} StoreKind;

typedef struct {
    StoreKind kind;
    int size;                   /* WRITE: bytes; FILL: element bytes */
    bool has_rep;               /* FILL */
    const NasmOperand *memory;  /* WRITE */
    unsigned used;              /* registers of the address (bit per GPR index) */
} Store;

static int string_element_size(Str word) {
    char last = word.data[word.length - 1];
    return last == 'b' ? 1 : last == 'w' ? 2 : last == 'd' ? 4 : last == 'q' ? 8 : 0;
}

static bool has_prefix(const NasmOperation *op, const char *prefix) {
    for (size_t i = 0; i < op->prefix_count; i++) {
        if (str_equal(op->prefixes[i], str_from_cstr(prefix))) {
            return true;
        }
    }
    return false;
}

static Store classify(const NasmOperation *op) {
    Store store = { 0 };
    Str word = op->word;
    bool is_string = op->operand_count == 0 || (op->operand_count == 1
                                                && op->operands[0].kind == NASM_OPERAND_MEMORY);
    if (str_starts_with(word, STR_LIT("stos")) && is_string) {
        store.kind = STORE_FILL;
        store.size = word.length == 5 ? string_element_size(word)
                                      : op->operand_count == 1 ? op->operands[0].size : 0;
        store.has_rep = has_prefix(op, "rep") || has_prefix(op, "repe")
                        || has_prefix(op, "repz") || has_prefix(op, "repne")
                        || has_prefix(op, "repnz");
        if (store.size != 1 && store.size != 2 && store.size != 4 && store.size != 8) {
            store.kind = STORE_UNSEEN;
        }
        return store;
    }
    if (str_starts_with(word, STR_LIT("movs")) && is_string) {
        store.kind = STORE_UNSEEN;
        return store;
    }
    const NasmOperand *memory = nullptr;
    size_t memory_index = 0;
    for (size_t i = 0; i < op->operand_count; i++) {
        if (op->operands[i].kind == NASM_OPERAND_MEMORY) {
            memory = &op->operands[i];
            memory_index = i;
            break;
        }
    }
    if (memory == nullptr) {
        return store;
    }
    static const char *const ATOMIC[] = { "xchg", "xadd", "cmpxchg", "cmpxchg8b",
                                          "cmpxchg16b", nullptr };
    if (in_list(word, ATOMIC)) {
        store.kind = STORE_UNSEEN;
        return store;
    }
    if (memory_index != 0 || in_list(word, READS_ONLY)) {
        return store;
    }
    bool is_write = in_list(word, WRITES_FIRST) || is_set_cc(word);
    if (!is_write) {
        store.kind = STORE_UNSEEN;      /* an instruction this list does not know */
        return store;
    }
    int base = gpr_index(memory->memory.base);
    int index = gpr_index(memory->memory.index);
    if (base == RSP || base == RBP || index == RSP || index == RBP) {
        store.kind = STORE_STACK;
        return store;
    }
    int size = memory->size;
    for (size_t i = 0; size == 0 && i < sizeof KNOWN_SIZES / sizeof KNOWN_SIZES[0]; i++) {
        if (str_equal(word, str_from_cstr(KNOWN_SIZES[i].word))) {
            size = KNOWN_SIZES[i].size;
        }
    }
    if (size == 0 && is_set_cc(word)) {
        size = 1;
    }
    if (size == 0 && op->operand_count >= 2 && op->operands[1].kind == NASM_OPERAND_REGISTER) {
        size = op->operands[1].reg.width / 8;
    }
    bool has_segment = memory->memory.segment != nullptr;
    size_t open;
    if (size <= 0 || size > 32 || has_segment || !str_find(memory->text, STR_LIT("["), &open)
        || has_prefix(op, "lock")) {
        store.kind = STORE_UNSEEN;
        return store;
    }
    store.kind = STORE_WRITE;
    store.size = size;
    store.memory = memory;
    if (base >= 0) {
        store.used |= 1u << base;
    }
    if (index >= 0) {
        store.used |= 1u << index;
    }
    return store;
}

/* "[...]" of a memory operand, without a size keyword in front. */
static Str bracketed(Str text) {
    size_t open = 0;
    while (open < text.length && text.data[open] != '[') {
        open++;
    }
    size_t close = text.length;
    while (close > open && text.data[close - 1] != ']') {
        close--;
    }
    return str_slice(text, open, close);
}

/* ------------------------------------------------------------------ output */

typedef struct {
    Arena *arena;
    StrBuilder out;
    Str file;                   /* where NASM thinks the next line comes from */
    int line;                   /*   (0: unknown, a %line is needed) */
    Vec files;                  /* Str: the map's file table */
    Map file_index;             /* path -> index + 1 */
    StrBuilder map;             /* the map's instruction entries */
    size_t instructions;
} Writer;

static uint32_t file_number(Writer *writer, Str path) {
    uintptr_t known = (uintptr_t)map_get(&writer->file_index, path);
    if (known != 0) {
        return (uint32_t)(known - 1);
    }
    *(Str *)vec_push(&writer->files) = path;
    map_put(&writer->file_index, path, (void *)(uintptr_t)writer->files.count);
    return (uint32_t)(writer->files.count - 1);
}

/* An original line, at its own place. */
static void put_original(Writer *writer, Str text, NasmPosition position) {
    if (writer->line != position.line || !str_equal(writer->file, position.file)) {
        str_builder_append_format(&writer->out, "%%line %d+1 %.*s\n", position.line,
                                  STR_PRINT(position.file));
    }
    str_builder_append(&writer->out, text);
    str_builder_append_char(&writer->out, '\n');
    writer->file = position.file;
    writer->line = position.line + 1;
}

/* Starts added lines, all attributed to `position`. */
static void begin_added(Writer *writer, NasmPosition position) {
    str_builder_append_format(&writer->out, "%%line %d+0 %.*s\n", position.line,
                              STR_PRINT(position.file));
    writer->line = 0;
}

[[gnu::format(gnu_printf, 2, 3)]]
static void add(Writer *writer, const char *format, ...);

static void add(Writer *writer, const char *format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    str_builder_append_char(&writer->out, ' ');
    str_builder_append(&writer->out, str_from_cstr(buffer));
    str_builder_append_char(&writer->out, '\n');
}

static const unsigned SLOT_POINTER = TFX_TEB_SLOTS + 8 * TFX_SLOT_POINTER;
static const unsigned SLOT_SAVE_A = TFX_TEB_SLOTS + 8 * TFX_SLOT_SAVE_A;
static const unsigned SLOT_SAVE_B = TFX_TEB_SLOTS + 8 * TFX_SLOT_SAVE_B;

static void add_block(Writer *writer, size_t label) {
    add(writer, "mov [gs:0x%X], rax", SLOT_SAVE_A);
    add(writer, "mov rax, [gs:0x%X]", SLOT_POINTER);
    add(writer, "mov dword [rax], ..@tfi%zu wrt ..imagebase", label);
    add(writer, "lea rax, [rax + 4]");
    add(writer, "mov [gs:0x%X], rax", SLOT_POINTER);
    add(writer, "mov rax, [gs:0x%X]", SLOT_SAVE_A);
}

static void add_fill(Writer *writer, const Store *store) {
    add(writer, "mov [gs:0x%X], rdx", SLOT_SAVE_A);
    add(writer, "mov rdx, [gs:0x%X]", SLOT_POINTER);
    add(writer, "mov dword [rdx], 0x%X", TFX_FILL | (unsigned)store->size);
    add(writer, "mov [rdx + 4], rdi");
    if (store->has_rep) {
        add(writer, "mov [rdx + 12], rcx");
    } else {
        add(writer, "mov qword [rdx + 12], 1");
    }
    add(writer, "mov [rdx + 20], rax");
    add(writer, "lea rdx, [rdx + 28]");
    add(writer, "mov [gs:0x%X], rdx", SLOT_POINTER);
    add(writer, "mov rdx, [gs:0x%X]", SLOT_SAVE_A);
}

static void add_write(Writer *writer, const Store *store) {
    int p;
    int a;
    pick_scratch(store->used, &p, &a);
    Str address = bracketed(store->memory->text);
    int size = store->size;
    int padded = (size + 3) / 4 * 4;
    int length = 12 + (padded < 4 ? 4 : padded);
    add(writer, "mov [gs:0x%X], %s", SLOT_SAVE_A, GPR64[p]);
    add(writer, "mov [gs:0x%X], %s", SLOT_SAVE_B, GPR64[a]);
    add(writer, "mov %s, [gs:0x%X]", GPR64[p], SLOT_POINTER);
    add(writer, "mov dword [%s], 0x%X", GPR64[p], TFX_WRITE | (unsigned)size);
    add(writer, "lea %s, %.*s", GPR64[a], STR_PRINT(address));
    add(writer, "mov [%s + 4], %s", GPR64[p], GPR64[a]);
    int offset = 0;
    while (offset < size) {
        int left = size - offset;
        int piece = left >= 8 ? 8 : left >= 4 ? 4 : left >= 2 ? 2 : 1;
        if (offset > 0) {
            add(writer, "lea %s, %.*s", GPR64[a], STR_PRINT(address));
        }
        if (piece == 8) {
            add(writer, "mov %s, [%s + %d]", GPR64[a], GPR64[a], offset);
            add(writer, "mov [%s + %d], %s", GPR64[p], 12 + offset, GPR64[a]);
        } else {
            const char *load = piece == 4 ? "mov %s, dword [%s + %d]"
                             : piece == 2 ? "movzx %s, word [%s + %d]"
                                          : "movzx %s, byte [%s + %d]";
            add(writer, load, GPR32[a], GPR64[a], offset);
            add(writer, "mov [%s + %d], %s", GPR64[p], 12 + offset, GPR32[a]);
        }
        offset += piece;
    }
    add(writer, "lea %s, [%s + %d]", GPR64[p], GPR64[p], length);
    add(writer, "mov [gs:0x%X], %s", SLOT_POINTER, GPR64[p]);
    add(writer, "mov %s, [gs:0x%X]", GPR64[a], SLOT_SAVE_B);
    add(writer, "mov %s, [gs:0x%X]", GPR64[p], SLOT_SAVE_A);
}

/* ------------------------------------------------------------------ sections and labels */

static bool is_data_section(Str name) {
    static const char *const DATA[] = {
        ".data", ".bss", ".rdata", ".rodata", ".tls", ".pdata", ".xdata", ".idata", ".edata",
        ".reloc", ".CRT", ".tfmap", nullptr,
    };
    for (size_t i = 0; DATA[i] != nullptr; i++) {
        if (str_starts_with(name, str_from_cstr(DATA[i]))) {
            return true;
        }
    }
    return false;
}

static Str first_word(Str text) {
    text = nasm_trim(text);
    size_t end = 0;
    while (end < text.length && !nasm_is_space(text.data[end])) {
        end++;
    }
    return str_slice(text, 0, end);
}

/* Splits "label: instruction" after the label (and its colon). */
static size_t label_end(Str text) {
    size_t at = 0;
    while (at < text.length && nasm_is_space(text.data[at])) {
        at++;
    }
    while (at < text.length && (nasm_is_name_char(text.data[at]) || text.data[at] == '.'
                                || text.data[at] == '$')) {
        at++;
    }
    while (at < text.length && nasm_is_space(text.data[at])) {
        at++;
    }
    if (at < text.length && text.data[at] == ':') {
        at++;
    }
    return at;
}

/* ------------------------------------------------------------------ the map */

static void put_map(Writer *writer) {
    StrBuilder *out = &writer->out;
    str_builder_append(out, STR_LIT("[section .tfmap rdata align=4]\n"));
    str_builder_append(out, STR_LIT("..@tfmap_start:\n"));
    str_builder_append_format(out,
                              " dd 0x%X, ..@tfmap_end - ..@tfmap_start, %zu, %zu, "
                              "__tf_frame wrt ..imagebase\n",
                              TFX_MAP_MAGIC, writer->files.count, writer->instructions);
    for (size_t i = 0; i < writer->files.count; i++) {
        Str path = *(Str *)vec_at(&writer->files, i);
        str_builder_append_format(out, " dd %zu\n", path.length);
        for (size_t at = 0; at < path.length; at += 16) {
            str_builder_append(out, STR_LIT(" db "));
            for (size_t k = at; k < path.length && k < at + 16; k++) {
                str_builder_append_format(out, k == at ? "%u" : ",%u",
                                          (unsigned)(uint8_t)path.data[k]);
            }
            str_builder_append_char(out, '\n');
        }
        str_builder_append(out, STR_LIT(" align 4, db 0\n"));
    }
    str_builder_append(out, str_builder_result(&writer->map));
    str_builder_append(out, STR_LIT("..@tfmap_end:\n"));
}

/* ------------------------------------------------------------------ the unit */

Str tfx_instrument(Arena *arena, const Vec *lines, const TfxOptions *options, TfxStats *stats) {
    memset(stats, 0, sizeof *stats);
    Writer writer = { .arena = arena };
    str_builder_init(&writer.out, arena);
    str_builder_init(&writer.map, arena);
    vec_init(&writer.files, arena, sizeof(Str));
    map_init(&writer.file_index, arena);

    NasmLineParser parser;
    nasm_parser_init(&parser, arena);
    bool in_code = true;
    bool block_pending = true;
    bool frame_pending = false;     /* the marker named a line with no instruction (a label):
                                       the next instruction is the marker */
    bool has_frame = options->frame_file.length > 0;
    str_builder_append(&writer.out, STR_LIT("extern __tf_frame\n"));

    for (size_t i = 0; i < lines->count; i++) {
        const NasmLine *line = vec_at(lines, i);
        NasmStatement statement = nasm_parse_line(&parser, line);
        const NasmOperation *op = &statement.op;
        bool is_section = str_equal(op->word, STR_LIT("section"))
                          || str_equal(op->word, STR_LIT("segment"));
        if (op->kind == NASM_OP_DIRECTIVE && is_section) {
            in_code = !is_data_section(first_word(op->args));
            block_pending = true;
        }
        bool is_label = statement.label != nullptr && !statement.label->is_special;
        bool is_marked_line = has_frame && line->site.line == options->frame_line
                              && file_same_path(line->site.file, options->frame_file);
        if (!in_code || op->kind != NASM_OP_INSTRUCTION) {
            frame_pending = frame_pending || (in_code && is_marked_line && stats->frames == 0);
            put_original(&writer, line->text, line->position);
            if (in_code && is_label) {
                block_pending = true;
            }
            if (in_code && (op->kind == NASM_OP_DATA || op->kind == NASM_OP_RESERVE)) {
                block_pending = false;
            }
            if (in_code && op->kind == NASM_OP_UNKNOWN) {
                block_pending = true;
                stats->unseen += 1;
            }
            continue;
        }

        bool is_frame = (is_marked_line || frame_pending) && stats->frames == 0;
        frame_pending = false;
        bool starts_block = block_pending || is_label || is_frame;
        Store store = classify(op);
        Str text = line->text;
        if (statement.label != nullptr) {
            size_t split = label_end(text);
            put_original(&writer, str_slice(text, 0, split), line->position);
            text = str_slice(text, split, text.length);
        }
        size_t label = writer.instructions++;
        bool has_before = starts_block || store.kind == STORE_FILL;
        if (has_before) {
            begin_added(&writer, line->position);
            if (is_frame) {
                add(&writer, "call __tf_frame");
                stats->frames += 1;
            }
            if (starts_block) {
                add_block(&writer, label);
                stats->blocks += 1;
            }
            if (store.kind == STORE_FILL) {
                add_fill(&writer, &store);
                stats->fills += 1;
            }
        }
        put_original(&writer, str_format(arena, "..@tfi%zu: %.*s", label, STR_PRINT(text)),
                     line->position);
        if (store.kind == STORE_WRITE) {
            begin_added(&writer, line->position);
            add_write(&writer, &store);
            stats->writes += 1;
        }
        stats->instructions += 1;
        stats->stack += store.kind == STORE_STACK;
        stats->unseen += store.kind == STORE_UNSEEN;

        unsigned flags = (starts_block ? TFX_INSTRUCTION_BLOCK : 0)
                         | (store.kind == STORE_WRITE ? TFX_INSTRUCTION_WRITE : 0)
                         | (store.kind == STORE_FILL ? TFX_INSTRUCTION_FILL : 0)
                         | (store.kind == STORE_UNSEEN ? TFX_INSTRUCTION_UNSEEN : 0)
                         | (store.kind == STORE_STACK ? TFX_INSTRUCTION_STACK : 0)
                         | (is_frame ? TFX_INSTRUCTION_FRAME : 0)
                         | (is_jump(op->word) ? TFX_INSTRUCTION_JUMP : 0);
        str_builder_append_format(&writer.map, " dd ..@tfi%zu wrt ..imagebase, %u, %d, %u\n",
                                  label, file_number(&writer, line->site.file), line->site.line,
                                  flags);
        block_pending = ends_block(op->word) || op->times != nullptr;
    }
    put_map(&writer);
    return str_builder_result(&writer.out);
}
