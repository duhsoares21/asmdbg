/*
 * timeflow/x64_emit.c — see x64_emit.h.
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
#include "timeflow/x64_emit.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "nasm/shows_frame.h"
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
    "verw", "lea", "mul", "imul", "div", "idiv",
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

bool tfx_is_jump(Str word) {
    static const char *const LOOPS[] = { "loop", "loope", "loopne", "loopz", "loopnz", nullptr };
    return (word.length >= 2 && word.data[0] == 'j') || in_list(word, LOOPS);
}

bool tfx_ends_block(Str word) {
    static const char *const ENDERS[] = {
        "call", "ret", "retn", "retf", "iret", "iretd", "iretq", "loop", "loope", "loopne",
        "loopz", "loopnz", "ud2", "hlt", "int", "int3", "syscall", nullptr,
    };
    return (word.length >= 2 && word.data[0] == 'j') || in_list(word, ENDERS);
}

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

TfxStore tfx_classify(const NasmOperation *op) {
    TfxStore store = { 0 };
    Str word = op->word;
    bool is_string = op->operand_count == 0 || (op->operand_count == 1
                                                && op->operands[0].kind == NASM_OPERAND_MEMORY);
    if (str_starts_with(word, STR_LIT("stos")) && is_string) {
        store.kind = TFX_STORE_FILL;
        store.size = word.length == 5 ? string_element_size(word)
                                      : op->operand_count == 1 ? op->operands[0].size : 0;
        store.has_rep = has_prefix(op, "rep") || has_prefix(op, "repe")
                        || has_prefix(op, "repz") || has_prefix(op, "repne")
                        || has_prefix(op, "repnz");
        if (store.size != 1 && store.size != 2 && store.size != 4 && store.size != 8) {
            store.kind = TFX_STORE_UNSEEN;
        }
        return store;
    }
    if (str_starts_with(word, STR_LIT("movs")) && is_string) {
        store.kind = TFX_STORE_UNSEEN;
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
        store.kind = TFX_STORE_UNSEEN;
        return store;
    }
    if (memory_index != 0 || in_list(word, READS_ONLY)) {
        return store;
    }
    bool is_write = in_list(word, WRITES_FIRST) || is_set_cc(word);
    if (!is_write) {
        store.kind = TFX_STORE_UNSEEN;      /* an instruction this list does not know */
        return store;
    }
    int base = gpr_index(memory->memory.base);
    int index = gpr_index(memory->memory.index);
    if (base == RSP || base == RBP || index == RSP || index == RBP) {
        store.kind = TFX_STORE_STACK;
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
        store.kind = TFX_STORE_UNSEEN;
        return store;
    }
    store.kind = TFX_STORE_WRITE;
    store.size = size;
    store.memory = memory;
    store.memory_index = memory_index;
    if (base >= 0) {
        store.used |= 1u << base;
    }
    if (index >= 0) {
        store.used |= 1u << index;
    }
    return store;
}

/* ------------------------------------------------------------------ painting calls */

static const char IMPORT_PREFIX[] = "__imp_";

/* The symbol `operand` names: a branch's target or the variable of a memory operand. */
static Str operand_symbol(const NasmOperand *operand) {
    const NasmNode *root = operand->kind == NASM_OPERAND_IMMEDIATE ? operand->expr.root
                           : operand->kind == NASM_OPERAND_MEMORY
                                   && operand->memory.displacement != nullptr
                               ? operand->memory.displacement->root
                               : nullptr;
    return root != nullptr && root->kind == NASM_NODE_SYMBOL ? root->text : (Str){ 0 };
}

bool tfx_is_painting_call(TfxCalls *calls, const NasmOperation *op) {
    if (op->operand_count == 0) {
        return false;
    }
    const NasmOperand *first = &op->operands[0];
    int reg = first->kind == NASM_OPERAND_REGISTER ? gpr_index(&first->reg) : -1;
    if (!str_equal(op->word, STR_LIT("call"))) {
        if (reg >= 0) {         /* it may be written: what it pointed to is forgotten */
            bool is_load = str_equal(op->word, STR_LIT("mov")) && op->operand_count == 2
                           && op->operands[1].kind == NASM_OPERAND_MEMORY;
            Str symbol = is_load ? operand_symbol(&op->operands[1]) : (Str){ 0 };
            bool is_import = str_starts_with(symbol, STR_LIT(IMPORT_PREFIX));
            calls->pointed[reg] = is_import ? symbol : (Str){ 0 };
        }
        return false;
    }
    Str name = reg >= 0 ? calls->pointed[reg] : operand_symbol(first);
    if (str_starts_with(name, STR_LIT(IMPORT_PREFIX))) {
        name = str_slice(name, sizeof IMPORT_PREFIX - 1, name.length);
    }
    static const int VOLATILE[] = { 0, 1, 2, 8, 9, 10, 11 };    /* rax, rcx, rdx, r8-r11 */
    for (size_t i = 0; i < sizeof VOLATILE / sizeof VOLATILE[0]; i++) {
        calls->pointed[VOLATILE[i]] = (Str){ 0 };
    }
    return paints_window(name);
}

/* ------------------------------------------------------------------ output */

void tfx_writer_init(TfxWriter *writer, Arena *arena, TfxSyntax syntax) {
    memset(writer, 0, sizeof *writer);
    writer->arena = arena;
    writer->syntax = syntax;
    str_builder_init(&writer->out, arena);
    str_builder_init(&writer->map, arena);
    vec_init(&writer->files, arena, sizeof(Str));
    map_init(&writer->file_index, arena);
}

void tfx_add(TfxWriter *writer, const char *format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    str_builder_append_char(&writer->out, writer->syntax == TFX_SYNTAX_GAS ? '\t' : ' ');
    str_builder_append(&writer->out, str_from_cstr(buffer));
    str_builder_append_char(&writer->out, '\n');
}

Str tfx_label(TfxWriter *writer, size_t label) {
    return str_format(writer->arena, writer->syntax == TFX_SYNTAX_GAS ? ".Ltfi%zu" : "..@tfi%zu",
                      label);
}

static const unsigned SLOT_POINTER = TFX_TEB_SLOTS + 8 * TFX_SLOT_POINTER;
static const unsigned SLOT_SAVE_A = TFX_TEB_SLOTS + 8 * TFX_SLOT_SAVE_A;
static const unsigned SLOT_SAVE_B = TFX_TEB_SLOTS + 8 * TFX_SLOT_SAVE_B;

/* A size keyword: "dword" (NASM) or "DWORD PTR" (GAS). */
static const char *sized(const TfxWriter *writer, const char *nasm) {
    if (writer->syntax == TFX_SYNTAX_NASM) {
        return nasm;
    }
    return strcmp(nasm, "byte") == 0 ? "BYTE PTR" : strcmp(nasm, "word") == 0 ? "WORD PTR"
         : strcmp(nasm, "dword") == 0 ? "DWORD PTR" : "QWORD PTR";
}

static void save_slot(TfxWriter *writer, unsigned slot, const char *reg) {
    if (writer->syntax == TFX_SYNTAX_GAS) {
        tfx_add(writer, "mov QWORD PTR gs:[0x%X], %s", slot, reg);
    } else {
        tfx_add(writer, "mov [gs:0x%X], %s", slot, reg);
    }
}

static void load_slot(TfxWriter *writer, const char *reg, unsigned slot) {
    if (writer->syntax == TFX_SYNTAX_GAS) {
        tfx_add(writer, "mov %s, QWORD PTR gs:[0x%X]", reg, slot);
    } else {
        tfx_add(writer, "mov %s, [gs:0x%X]", reg, slot);
    }
}

void tfx_add_frame(TfxWriter *writer) {
    tfx_add(writer, "call __tf_frame");
}

void tfx_add_painted(TfxWriter *writer) {
    tfx_add(writer, "call __tf_painted");
}

void tfx_add_block(TfxWriter *writer, size_t label) {
    save_slot(writer, SLOT_SAVE_A, "rax");
    load_slot(writer, "rax", SLOT_POINTER);
    if (writer->syntax == TFX_SYNTAX_GAS) {
        /* mov dword [rax], imm32 with the label's RVA as the immediate: GNU as has no
           image-relative immediate in an instruction, but .rva works anywhere */
        tfx_add(writer, ".byte 0xC7, 0x00");
        tfx_add(writer, ".rva .Ltfi%zu", label);
    } else {
        tfx_add(writer, "mov dword [rax], ..@tfi%zu wrt ..imagebase", label);
    }
    tfx_add(writer, "lea rax, [rax + 4]");
    save_slot(writer, SLOT_POINTER, "rax");
    load_slot(writer, "rax", SLOT_SAVE_A);
}

void tfx_add_fill(TfxWriter *writer, const TfxStore *store) {
    save_slot(writer, SLOT_SAVE_A, "rdx");
    load_slot(writer, "rdx", SLOT_POINTER);
    tfx_add(writer, "mov %s [rdx], 0x%X", sized(writer, "dword"),
            TFX_FILL | (unsigned)store->size);
    tfx_add(writer, "mov [rdx + 4], rdi");
    if (store->has_rep) {
        tfx_add(writer, "mov [rdx + 12], rcx");
    } else {
        tfx_add(writer, "mov %s [rdx + 12], 1", sized(writer, "qword"));
    }
    tfx_add(writer, "mov [rdx + 20], rax");
    tfx_add(writer, "lea rdx, [rdx + 28]");
    save_slot(writer, SLOT_POINTER, "rdx");
    load_slot(writer, "rdx", SLOT_SAVE_A);
}

void tfx_add_write(TfxWriter *writer, const TfxStore *store, Str address) {
    int p;
    int a;
    pick_scratch(store->used, &p, &a);
    int size = store->size;
    int padded = (size + 3) / 4 * 4;
    int length = 12 + (padded < 4 ? 4 : padded);
    save_slot(writer, SLOT_SAVE_A, GPR64[p]);
    save_slot(writer, SLOT_SAVE_B, GPR64[a]);
    load_slot(writer, GPR64[p], SLOT_POINTER);
    tfx_add(writer, "mov %s [%s], 0x%X", sized(writer, "dword"), GPR64[p],
            TFX_WRITE | (unsigned)size);
    tfx_add(writer, "lea %s, %.*s", GPR64[a], STR_PRINT(address));
    tfx_add(writer, "mov [%s + 4], %s", GPR64[p], GPR64[a]);
    int offset = 0;
    while (offset < size) {
        int left = size - offset;
        int piece = left >= 8 ? 8 : left >= 4 ? 4 : left >= 2 ? 2 : 1;
        if (offset > 0) {
            tfx_add(writer, "lea %s, %.*s", GPR64[a], STR_PRINT(address));
        }
        if (piece == 8) {
            tfx_add(writer, "mov %s, [%s + %d]", GPR64[a], GPR64[a], offset);
            tfx_add(writer, "mov [%s + %d], %s", GPR64[p], 12 + offset, GPR64[a]);
        } else {
            const char *load = piece == 4 ? "mov" : "movzx";
            const char *keyword = piece == 4 ? "dword" : piece == 2 ? "word" : "byte";
            tfx_add(writer, "%s %s, %s [%s + %d]", load, GPR32[a], sized(writer, keyword),
                    GPR64[a], offset);
            tfx_add(writer, "mov [%s + %d], %s", GPR64[p], 12 + offset, GPR32[a]);
        }
        offset += piece;
    }
    tfx_add(writer, "lea %s, [%s + %d]", GPR64[p], GPR64[p], length);
    save_slot(writer, SLOT_POINTER, GPR64[p]);
    load_slot(writer, GPR64[a], SLOT_SAVE_B);
    load_slot(writer, GPR64[p], SLOT_SAVE_A);
}

/* ------------------------------------------------------------------ the map */

unsigned tfx_flags(bool starts_block, const TfxStore *store, bool is_frame, Str word) {
    return (starts_block ? TFX_INSTRUCTION_BLOCK : 0)
           | (store->kind == TFX_STORE_WRITE ? TFX_INSTRUCTION_WRITE : 0)
           | (store->kind == TFX_STORE_FILL ? TFX_INSTRUCTION_FILL : 0)
           | (store->kind == TFX_STORE_UNSEEN ? TFX_INSTRUCTION_UNSEEN : 0)
           | (store->kind == TFX_STORE_STACK ? TFX_INSTRUCTION_STACK : 0)
           | (is_frame ? TFX_INSTRUCTION_FRAME : 0)
           | (tfx_is_jump(word) ? TFX_INSTRUCTION_JUMP : 0);
}

static uint32_t file_number(TfxWriter *writer, Str path) {
    uintptr_t known = (uintptr_t)map_get(&writer->file_index, path);
    if (known != 0) {
        return (uint32_t)(known - 1);
    }
    *(Str *)vec_push(&writer->files) = path;
    map_put(&writer->file_index, path, (void *)(uintptr_t)writer->files.count);
    return (uint32_t)(writer->files.count - 1);
}

void tfx_map_entry(TfxWriter *writer, size_t label, Str file, int line, unsigned flags) {
    uint32_t number = file_number(writer, file);
    if (writer->syntax == TFX_SYNTAX_GAS) {
        str_builder_append_format(&writer->map, "\t.rva .Ltfi%zu\n\t.long %u, %d, %u\n", label,
                                  number, line, flags);
    } else {
        str_builder_append_format(&writer->map, " dd ..@tfi%zu wrt ..imagebase, %u, %d, %u\n",
                                  label, number, line, flags);
    }
}

void tfx_count(TfxStats *stats, const TfxStore *store) {
    stats->instructions += 1;
    stats->stack += store->kind == TFX_STORE_STACK;
    stats->unseen += store->kind == TFX_STORE_UNSEEN;
}

static void put_map_nasm(TfxWriter *writer) {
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

static void put_map_gas(TfxWriter *writer) {
    StrBuilder *out = &writer->out;
    str_builder_append(out, STR_LIT("\t.section .tfmap,\"dr\"\n\t.p2align 2\n"));
    str_builder_append(out, STR_LIT(".Ltfmap_start:\n"));
    str_builder_append_format(out, "\t.long 0x%X, .Ltfmap_end - .Ltfmap_start, %zu, %zu\n",
                              TFX_MAP_MAGIC, writer->files.count, writer->instructions);
    str_builder_append(out, STR_LIT("\t.rva __tf_frame\n"));
    for (size_t i = 0; i < writer->files.count; i++) {
        Str path = *(Str *)vec_at(&writer->files, i);
        str_builder_append_format(out, "\t.long %zu\n", path.length);
        for (size_t at = 0; at < path.length; at += 16) {
            str_builder_append(out, STR_LIT("\t.byte "));
            for (size_t k = at; k < path.length && k < at + 16; k++) {
                str_builder_append_format(out, k == at ? "%u" : ",%u",
                                          (unsigned)(uint8_t)path.data[k]);
            }
            str_builder_append_char(out, '\n');
        }
        str_builder_append(out, STR_LIT("\t.p2align 2, 0\n"));
    }
    str_builder_append(out, str_builder_result(&writer->map));
    str_builder_append(out, STR_LIT(".Ltfmap_end:\n"));
}

void tfx_put_map(TfxWriter *writer) {
    if (writer->syntax == TFX_SYNTAX_GAS) {
        put_map_gas(writer);
    } else {
        put_map_nasm(writer);
    }
}
