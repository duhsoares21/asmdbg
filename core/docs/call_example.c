/*
 * docs/call_example.c — generated call examples. See call_example.h.
 *
 * Both generators first give every parameter a .bss label and resolve its type, then place
 * each argument by the ABI's rules, and finally write the text: "default rel", the extern,
 * the .bss labels aligned in a column, and the call in .text.
 */
#include "docs/call_example.h"

#include "base/map.h"
#include "docs/source_page.h"
#include "nasm/reserved.h"

typedef struct {
    Str label;
    const DocsType *type;
    size_t size;                /* bytes reserved in .bss */
} Argument;

typedef struct {
    Vec arguments;              /* Argument */
    const DocsType *result;
    Str result_label;
} Labels;

typedef struct {
    Str label;
    size_t size;
} BssLabel;

/* The pieces of the text being generated. */
typedef struct {
    Arena *arena;
    Vec bss;                    /* BssLabel */
    Vec lines;                  /* Str: the instructions, in order */
} Listing;

static const char *const SYSV_REGISTERS[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
static const char *const WIN64_REGISTERS[] = { "rcx", "rdx", "r8", "r9" };

/* ------------------------------------------------------------------ labels */

/* A label for `name`: with '$' in front when NASM reserves the word. */
static Str nasm_label(Arena *arena, Str name) {
    return nasm_is_reserved(name) ? str_format(arena, "$%.*s", STR_PRINT(name)) : name;
}

/* "result", with '_' added while a parameter has that name (ignoring case, as in Python). */
static Str result_name(Arena *arena, const Map *names) {
    Str name = STR_LIT("result");
    while (map_get(names, name) != nullptr) {
        name = str_format(arena, "%.*s_", STR_PRINT(name));
    }
    return name;
}

static bool make_labels(Arena *arena, const DocsPrototype *prototype, DocsTypes *types,
                        Labels *labels, Str *reason) {
    Map used;
    map_init(&used, arena);
    vec_init(&labels->arguments, arena, sizeof(Argument));
    for (size_t i = 0; i < prototype->parameters.count; i++) {
        const DocsParameter *parameter = vec_at(&prototype->parameters, i);
        const DocsType *type = docs_types_resolve(types, parameter->type);
        if (type->kind == DOCS_TYPE_UNKNOWN || type->kind == DOCS_TYPE_VOID) {
            *reason = str_format(arena, "%.*s: tipo desconhecido '%.*s' no parametro %.*s",
                                 STR_PRINT(prototype->name), STR_PRINT(parameter->type),
                                 STR_PRINT(parameter->name));
            return false;
        }
        map_put(&used, str_lower(arena, parameter->name), (void *)parameter);
        *(Argument *)vec_push(&labels->arguments) =
            (Argument){ nasm_label(arena, parameter->name), type, type->size };
    }
    labels->result = docs_types_resolve(types, prototype->return_type);
    if (labels->result->kind == DOCS_TYPE_UNKNOWN) {
        *reason = str_format(arena, "%.*s: tipo de retorno desconhecido '%.*s'",
                             STR_PRINT(prototype->name), STR_PRINT(prototype->return_type));
        return false;
    }
    labels->result_label = nasm_label(arena, result_name(arena, &used));
    return true;
}

static bool refuse_inline(Arena *arena, const DocsPrototype *prototype, Str *reason) {
    if (prototype->is_inline) {
        *reason = str_format(arena, "%.*s: funcao inline do header (sem simbolo para o call)",
                             STR_PRINT(prototype->name));
    }
    return prototype->is_inline;
}

/* ------------------------------------------------------------------ text */

static void emit(Listing *listing, Str line) {
    *(Str *)vec_push(&listing->lines) = line;
}

static void reserve(Listing *listing, Str label, size_t size) {
    *(BssLabel *)vec_push(&listing->bss) = (BssLabel){ label, size };
}

/* "[label]" or "[label+offset]". */
static Str memory(Arena *arena, Str label, size_t offset) {
    return offset > 0 ? str_format(arena, "[%.*s+%zu]", STR_PRINT(label), offset)
                      : str_format(arena, "[%.*s]", STR_PRINT(label));
}

/* The 32-bit name of a 64-bit register: rdi -> edi, r8 -> r8d. */
static Str low_dword(Arena *arena, const char *reg64) {
    return reg64[1] >= '0' && reg64[1] <= '9' ? str_format(arena, "%sd", reg64)
                                              : str_format(arena, "e%s", reg64 + 1);
}

static const char *size_word(size_t size) {
    return size == 2 ? "word" : "byte";
}

static const char *result_register(size_t size) {
    return size == 8 ? "rax" : size == 4 ? "eax" : size == 2 ? "ax" : "al";
}

static const char *float_move(size_t size) {
    return size == 4 ? "movss" : "movsd";
}

/* An integer argument into a register: 8 and 4 bytes as they are, 1 and 2 bytes widened
   (sign-extended for a signed integer). */
static void load_integer(Listing *listing, const char *reg64, const Argument *argument) {
    Arena *arena = listing->arena;
    Str source = memory(arena, argument->label, 0);
    size_t size = argument->type->size;
    if (size == 8) {
        emit(listing, str_format(arena, "mov %s, %.*s", reg64, STR_PRINT(source)));
    } else if (size == 4) {
        emit(listing, str_format(arena, "mov %.*s, %.*s", STR_PRINT(low_dword(arena, reg64)),
                                 STR_PRINT(source)));
    } else {
        bool is_signed = argument->type->is_signed && argument->type->kind == DOCS_TYPE_INTEGER;
        emit(listing, str_format(arena, "%s %.*s, %s %.*s", is_signed ? "movsx" : "movzx",
              STR_PRINT(low_dword(arena, reg64)), size_word(size), STR_PRINT(source)));
    }
}

static size_t round_to_qwords(size_t size) {
    return (size + 7) / 8 * 8;
}

static Str reservation(Arena *arena, size_t size) {
    switch (size) {
    case 1: return STR_LIT("resb 1");
    case 2: return STR_LIT("resw 1");
    case 4: return STR_LIT("resd 1");
    case 8: return STR_LIT("resq 1");
    default:
        return size % 8 == 0 ? str_format(arena, "resq %zu", size / 8)
                             : str_format(arena, "resb %zu", size);
    }
}

static Str listing_text(const Listing *listing, Str external) {
    Arena *arena = listing->arena;
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_format(&out, "default rel\nextern %.*s\n\n", STR_PRINT(external));
    if (listing->bss.count > 0) {
        /* The reservations line up two columns after the longest label. */
        size_t width = 0;
        for (size_t i = 0; i < listing->bss.count; i++) {
            size_t length = ((const BssLabel *)vec_at(&listing->bss, i))->label.length;
            width = length > width ? length : width;
        }
        width += 2;
        str_builder_append(&out, STR_LIT("section .bss\n"));
        for (size_t i = 0; i < listing->bss.count; i++) {
            const BssLabel *item = vec_at(&listing->bss, i);
            str_builder_append(&out, item->label);
            str_builder_append_char(&out, ':');
            for (size_t column = item->label.length + 1; column < width; column++) {
                str_builder_append_char(&out, ' ');
            }
            str_builder_append(&out, reservation(arena, item->size));
            str_builder_append_char(&out, '\n');
        }
        str_builder_append_char(&out, '\n');
    }
    str_builder_append(&out, STR_LIT("section .text"));
    for (size_t i = 0; i < listing->lines.count; i++) {
        str_builder_append_format(&out, "\n    %.*s",
                                  STR_PRINT(*(Str *)vec_at(&listing->lines, i)));
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ System V */

/* The SysV class of each eightbyte of a struct up to 16 bytes: 'i' INTEGER or 'f' SSE.
   Returns the count (1 or 2), or 0 when the struct goes in memory. */
static void mark_classes(const DocsType *type, size_t base, char classes[2], bool *is_misaligned) {
    for (size_t i = 0; i < type->fields.count; i++) {
        const DocsField *field = vec_at(&type->fields, i);
        size_t offset = base + field->offset;
        if (field->type->kind == DOCS_TYPE_STRUCT) {
            mark_classes(field->type, offset, classes, is_misaligned);
            continue;
        }
        if (offset % field->type->alignment != 0) {
            *is_misaligned = true;
            return;
        }
        if (field->type->kind != DOCS_TYPE_FLOAT) {
            classes[offset / 8] = 'i';
        }
    }
}

static size_t eightbyte_classes(const DocsType *type, char classes[2]) {
    if (type->size > 16 || type->size == 0) {
        return 0;
    }
    classes[0] = classes[1] = 'f';
    bool is_misaligned = false;
    mark_classes(type, 0, classes, &is_misaligned);
    return is_misaligned ? 0 : (type->size + 7) / 8;
}

static size_t count_class(const char *classes, size_t count, char wanted) {
    size_t found = 0;
    for (size_t i = 0; i < count; i++) {
        found += classes[i] == wanted;
    }
    return found;
}

typedef struct {
    const Argument *argument;
    size_t offset;
} StackSlot;

bool docs_call_example_sysv(Arena *arena, const DocsPrototype *prototype, DocsTypes *types,
                            Str *text, Str *reason) {
    Labels labels;
    if (refuse_inline(arena, prototype, reason)
        || !make_labels(arena, prototype, types, &labels, reason)) {
        return false;
    }
    Listing body = { .arena = arena };
    vec_init(&body.bss, arena, sizeof(BssLabel));
    vec_init(&body.lines, arena, sizeof(Str));
    Vec stack;
    vec_init(&stack, arena, sizeof(StackSlot));
    size_t next_register = 0;
    size_t next_xmm = 0;
    size_t sse_used = 0;
    const DocsType *result = labels.result;
    char classes[2];
    if (result->kind == DOCS_TYPE_STRUCT && eightbyte_classes(result, classes) == 0) {
        next_register = 1;
        Str result_address = memory(arena, labels.result_label, 0);
        emit(&body, str_format(arena, "lea rdi, %.*s", STR_PRINT(result_address)));
    }
    for (size_t i = 0; i < labels.arguments.count; i++) {
        Argument *argument = vec_at(&labels.arguments, i);
        const DocsType *type = argument->type;
        if (type->kind == DOCS_TYPE_INTEGER || type->kind == DOCS_TYPE_POINTER) {
            if (next_register < 6) {
                load_integer(&body, SYSV_REGISTERS[next_register++], argument);
            } else {
                *(StackSlot *)vec_push(&stack) = (StackSlot){ argument, 0 };
            }
        } else if (type->kind == DOCS_TYPE_FLOAT) {
            if (next_xmm < 8) {
                sse_used += 1;
                emit(&body, str_format(arena, "%s xmm%zu, %.*s", float_move(type->size), next_xmm++,
                      STR_PRINT(memory(arena, argument->label, 0))));
            } else {
                *(StackSlot *)vec_push(&stack) = (StackSlot){ argument, 0 };
            }
        } else {
            argument->size = round_to_qwords(type->size);
            size_t count = eightbyte_classes(type, classes);
            if (count > 0 && count_class(classes, count, 'i') <= 6 - next_register
                && count_class(classes, count, 'f') <= 8 - next_xmm) {
                for (size_t k = 0; k < count; k++) {
                    Str source = memory(arena, argument->label, k * 8);
                    if (classes[k] == 'i') {
                        emit(&body, str_format(arena, "mov %s, %.*s",
                                               SYSV_REGISTERS[next_register++], STR_PRINT(source)));
                    } else {
                        sse_used += 1;
                        emit(&body, str_format(arena, "movq xmm%zu, %.*s", next_xmm++,
                                               STR_PRINT(source)));
                    }
                }
            } else {
                for (size_t k = 0; k < argument->size / 8; k++) {
                    *(StackSlot *)vec_push(&stack) = (StackSlot){ argument, k * 8 };
                }
            }
        }
        reserve(&body, argument->label, argument->size);
    }

    Listing all = { .arena = arena, .bss = body.bss };
    vec_init(&all.lines, arena, sizeof(Str));
    if (stack.count % 2 != 0) {
        emit(&all, STR_LIT("sub rsp, 8"));
    }
    for (size_t i = stack.count; i-- > 0;) {
        const StackSlot *slot = vec_at(&stack, i);
        if (slot->argument->type->kind != DOCS_TYPE_STRUCT && slot->argument->type->size < 8) {
            load_integer(&all, "rax", slot->argument);
            emit(&all, STR_LIT("push rax"));
        } else {
            Str source = memory(arena, slot->argument->label, slot->offset);
            emit(&all, str_format(arena, "push qword %.*s", STR_PRINT(source)));
        }
    }
    for (size_t i = 0; i < body.lines.count; i++) {
        emit(&all, *(Str *)vec_at(&body.lines, i));
    }
    if (prototype->is_variadic) {
        if (sse_used > 0) {
            emit(&all, str_format(arena, "mov eax, %zu", sse_used));
        } else {
            emit(&all, STR_LIT("xor eax, eax"));
        }
    }
    emit(&all, str_format(arena, "call %.*s wrt ..plt", STR_PRINT(prototype->name)));
    if (stack.count > 0) {
        emit(&all, str_format(arena, "add rsp, %zu", (stack.count + stack.count % 2) * 8));
    }
    Str result_memory = memory(arena, labels.result_label, 0);
    size_t result_size = 0;
    if (result->kind == DOCS_TYPE_INTEGER || result->kind == DOCS_TYPE_POINTER) {
        result_size = result->size;
        emit(&all, str_format(arena, "mov %.*s, %s", STR_PRINT(result_memory),
                              result_register(result->size)));
    } else if (result->kind == DOCS_TYPE_FLOAT) {
        result_size = result->size;
        emit(&all, str_format(arena, "%s %.*s, xmm0", float_move(result->size),
                              STR_PRINT(result_memory)));
    } else if (result->kind == DOCS_TYPE_STRUCT) {
        result_size = round_to_qwords(result->size);
        size_t count = eightbyte_classes(result, classes);
        size_t next_integer = 0;
        size_t next_float = 0;
        for (size_t k = 0; k < count; k++) {
            Str target = memory(arena, labels.result_label, k * 8);
            if (classes[k] == 'i') {
                emit(&all, str_format(arena, "mov %.*s, %s", STR_PRINT(target),
                                      next_integer++ == 0 ? "rax" : "rdx"));
            } else {
                emit(&all, str_format(arena, "movq %.*s, xmm%zu", STR_PRINT(target), next_float++));
            }
        }
    }
    if (result_size > 0) {
        reserve(&all, labels.result_label, result_size);
    }
    *text = listing_text(&all, prototype->name);
    return true;
}

/* ------------------------------------------------------------------ Microsoft x64 */

static bool is_register_sized(size_t size) {
    return size == 1 || size == 2 || size == 4 || size == 8;
}

typedef struct {
    bool is_address;            /* the argument passes the address of its copy */
    const Argument *argument;
} StackArgument;

bool docs_call_example_win64(Arena *arena, const DocsPrototype *prototype, DocsTypes *types,
                             Str *text, Str *reason) {
    Labels labels;
    if (refuse_inline(arena, prototype, reason)
        || !make_labels(arena, prototype, types, &labels, reason)) {
        return false;
    }
    Listing loads = { .arena = arena };
    vec_init(&loads.bss, arena, sizeof(BssLabel));
    vec_init(&loads.lines, arena, sizeof(Str));
    Vec stack;
    vec_init(&stack, arena, sizeof(StackArgument));
    const DocsType *result = labels.result;
    bool is_hidden = result->kind == DOCS_TYPE_STRUCT && !is_register_sized(result->size);
    size_t position = 0;
    if (is_hidden) {
        Str result_address = memory(arena, labels.result_label, 0);
        emit(&loads, str_format(arena, "lea rcx, %.*s", STR_PRINT(result_address)));
        position = 1;
    }
    for (size_t i = 0; i < labels.arguments.count; i++) {
        Argument *argument = vec_at(&labels.arguments, i);
        const DocsType *type = argument->type;
        bool is_address = type->kind == DOCS_TYPE_STRUCT && !is_register_sized(type->size);
        if (is_address) {
            argument->size = round_to_qwords(type->size);
        }
        Str source = memory(arena, argument->label, 0);
        if (position >= 4) {
            *(StackArgument *)vec_push(&stack) = (StackArgument){ is_address, argument };
        } else if (is_address) {
            emit(&loads, str_format(arena, "lea %s, %.*s", WIN64_REGISTERS[position],
                                    STR_PRINT(source)));
        } else if (type->kind == DOCS_TYPE_FLOAT) {
            emit(&loads, str_format(arena, "%s xmm%zu, %.*s", float_move(type->size), position,
                                    STR_PRINT(source)));
        } else if (type->kind == DOCS_TYPE_STRUCT && type->size == 8) {
            emit(&loads, str_format(arena, "mov %s, %.*s", WIN64_REGISTERS[position],
                                    STR_PRINT(source)));
        } else if (type->kind == DOCS_TYPE_STRUCT && type->size == 4) {
            emit(&loads, str_format(arena, "mov %.*s, %.*s",
                                    STR_PRINT(low_dword(arena, WIN64_REGISTERS[position])),
                  STR_PRINT(source)));
        } else if (type->kind == DOCS_TYPE_STRUCT) {
            emit(&loads, str_format(arena, "movzx %.*s, %s %.*s",
                                    STR_PRINT(low_dword(arena, WIN64_REGISTERS[position])),
                  size_word(type->size), STR_PRINT(source)));
        } else {
            load_integer(&loads, WIN64_REGISTERS[position], argument);
        }
        reserve(&loads, argument->label, argument->size);
        position += 1;
    }
    size_t frame = (32 + stack.count * 8 + 15) / 16 * 16;
    Listing all = { .arena = arena, .bss = loads.bss };
    vec_init(&all.lines, arena, sizeof(Str));
    emit(&all, str_format(arena, "sub rsp, %zu", frame));
    for (size_t k = 0; k < stack.count; k++) {
        const StackArgument *slot = vec_at(&stack, k);
        const Argument *argument = slot->argument;
        Str source = memory(arena, argument->label, 0);
        Str target = str_format(arena, "[rsp+%zu]", 32 + k * 8);
        if (slot->is_address) {
            emit(&all, str_format(arena, "lea rax, %.*s", STR_PRINT(source)));
            emit(&all, str_format(arena, "mov %.*s, rax", STR_PRINT(target)));
        } else if (argument->type->kind == DOCS_TYPE_FLOAT) {
            emit(&all, str_format(arena, "%s xmm4, %.*s", float_move(argument->type->size),
                                  STR_PRINT(source)));
            emit(&all, str_format(arena, "%s %.*s, xmm4", float_move(argument->type->size),
                                  STR_PRINT(target)));
        } else if (argument->type->size < 8) {
            load_integer(&all, "rax", argument);
            emit(&all, str_format(arena, "mov %.*s, rax", STR_PRINT(target)));
        } else {
            emit(&all, str_format(arena, "mov rax, %.*s", STR_PRINT(source)));
            emit(&all, str_format(arena, "mov %.*s, rax", STR_PRINT(target)));
        }
    }
    if (prototype->is_variadic) {
        /* In a variadic call a float also goes in the integer register of its position. */
        size_t first = is_hidden ? 1 : 0;
        for (size_t k = 0; k < labels.arguments.count && k < 4 - first; k++) {
            const Argument *argument = vec_at(&labels.arguments, k);
            if (argument->type->kind == DOCS_TYPE_FLOAT) {
                emit(&loads, str_format(arena, "movq %s, xmm%zu", WIN64_REGISTERS[k + first],
                                        k + first));
            }
        }
    }
    for (size_t i = 0; i < loads.lines.count; i++) {
        emit(&all, *(Str *)vec_at(&loads.lines, i));
    }
    emit(&all, str_format(arena, "call [rel __imp_%.*s]", STR_PRINT(prototype->name)));
    emit(&all, str_format(arena, "add rsp, %zu", frame));
    Str result_memory = memory(arena, labels.result_label, 0);
    size_t result_size = 0;
    if (result->kind == DOCS_TYPE_INTEGER || result->kind == DOCS_TYPE_POINTER
        || (result->kind == DOCS_TYPE_STRUCT && !is_hidden)) {
        result_size = result->size;
        emit(&all, str_format(arena, "mov %.*s, %s", STR_PRINT(result_memory),
                              result_register(result->size)));
    } else if (result->kind == DOCS_TYPE_FLOAT) {
        result_size = result->size;
        emit(&all, str_format(arena, "%s %.*s, xmm0", float_move(result->size),
                              STR_PRINT(result_memory)));
    } else if (is_hidden) {
        result_size = round_to_qwords(result->size);
    }
    if (result_size > 0) {
        reserve(&all, labels.result_label, result_size);
    }
    *text = listing_text(&all, str_format(arena, "__imp_%.*s", STR_PRINT(prototype->name)));
    return true;
}

/* ------------------------------------------------------------------ C */

Str docs_call_example_c(Arena *arena, const DocsPrototype *prototype) {
    StrBuilder call;
    str_builder_init(&call, arena);
    str_builder_append_format(&call, "%.*s(", STR_PRINT(prototype->name));
    Map names;
    map_init(&names, arena);
    for (size_t i = 0; i < prototype->parameters.count; i++) {
        const DocsParameter *parameter = vec_at(&prototype->parameters, i);
        str_builder_append_format(&call, "%s%.*s", i > 0 ? ", " : "", STR_PRINT(parameter->name));
        map_put(&names, parameter->name, (void *)parameter);
    }
    str_builder_append(&call, STR_LIT(");"));
    Str return_type = prototype->return_type;
    if (str_equal(return_type, STR_LIT("void"))) {
        return str_builder_result(&call);
    }
    return str_format(arena, "%.*s%s%.*s = %.*s", STR_PRINT(return_type),
                      str_ends_with(return_type, STR_LIT("*")) ? "" : " ",
                      STR_PRINT(result_name(arena, &names)), STR_PRINT(str_builder_result(&call)));
}

/* ------------------------------------------------------------------ notes */

static void add_span(Vec *note, const char *text, DocsFormat format, const char *link) {
    *(DocsSpan *)vec_push(note) = (DocsSpan){ str_from_cstr(text), format, str_from_cstr(link) };
}

static void plain(Vec *note, const char *text) {
    add_span(note, text, DOCS_FORMAT_PLAIN, "");
}

static void code(Vec *note, const char *text) {
    add_span(note, text, DOCS_FORMAT_CODE, "");
}

static Vec *new_note(Arena *arena, Vec *notes) {
    Vec *note = vec_push(notes);
    vec_init(note, arena, sizeof(DocsSpan));
    return note;
}

static bool has_whole_word(Str text, Str word) {
    for (size_t at = 0; at + word.length <= text.length; at++) {
        if (str_starts_with(str_slice(text, at, text.length), word)
            && str_is_word_boundary(text, at) && str_is_word_boundary(text, at + word.length)) {
            return true;
        }
    }
    return false;
}

/* A line that sets al for a variadic call: "xor eax, eax" or "mov eax, N". */
static bool sets_vector_count(Str text) {
    size_t start = 0;
    while (start <= text.length) {
        size_t end = start;
        while (end < text.length && text.data[end] != '\n') {
            end += 1;
        }
        Str line = str_trim(str_slice(text, start, end));
        bool is_mov = str_starts_with(line, STR_LIT("mov eax, ")) && line.length > 9;
        for (size_t i = 9; is_mov && i < line.length; i++) {
            is_mov = line.data[i] >= '0' && line.data[i] <= '9';
        }
        if (is_mov || str_equal(line, STR_LIT("xor eax, eax"))) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

/* What the example calls: the word after the first "call ". */
static Str call_target(Arena *arena, Str text) {
    size_t at = 0;
    size_t found;
    while (str_find(str_slice(text, at, text.length), STR_LIT("call "), &found)) {
        size_t start = at + found + 5;
        size_t end = start;
        while (end < text.length && !str_is_space(text.data[end])) {
            end += 1;
        }
        if (end > start) {
            return str_copy(arena, str_slice(text, start, end));
        }
        at = start - 4;
    }
    return STR_LIT("func");
}

Vec docs_call_example_sysv_notes(Arena *arena, Str text) {
    Vec notes;
    vec_init(&notes, arena, sizeof(Vec));
    size_t ignored;
    if (str_find(text, STR_LIT("wrt ..plt"), &ignored)) {
        Vec *note = new_note(arena, &notes);
        code(note, "wrt ..plt");
        plain(note, " makes the call go through the PLT (relocation ");
        code(note, "R_X86_64_PLT32");
        plain(note, "). It is required in a PIE executable (the default of gcc/clang on current "
                    "distributions) and in shared libraries. If the program is linked with ");
        code(note, "-no-pie");
        plain(note, ", a plain ");
        Str call = str_format(arena, "call %.*s", STR_PRINT(call_target(arena, text)));
        *(DocsSpan *)vec_push(note) = (DocsSpan){ call, DOCS_FORMAT_CODE, STR_LIT("") };
        plain(note, " also works: the linker creates the PLT entry by itself. See NASM ");
        add_span(note, "9.10.3", DOCS_FORMAT_PLAIN, "nasm/9.10#section-9.10.3");
        plain(note, ".");
    }
    if (str_starts_with(text, STR_LIT("default rel"))) {
        Vec *note = new_note(arena, &notes);
        code(note, "default rel");
        plain(note, " makes ");
        code(note, "[label]");
        plain(note, " RIP-relative. Without it the address is an absolute 32-bit value, which only "
                    "links with ");
        code(note, "-no-pie");
        plain(note, " (in a PIE the linker rejects it); writing ");
        code(note, "[rel label]");
        plain(note, " on each operand is the same thing (NASM 3 warns, ");
        code(note, "implicit-abs-deprecated");
        plain(note, ", when neither is written). See NASM ");
        add_span(note, "8.2", DOCS_FORMAT_PLAIN, "nasm/8.2");
        plain(note, ".");
    }
    if (has_whole_word(text, STR_LIT("movzx")) || has_whole_word(text, STR_LIT("movsx"))) {
        Vec *note = new_note(arena, &notes);
        code(note, "movzx");
        plain(note, "/");
        code(note, "movsx");
        plain(note, " widen 8- and 16-bit arguments (bool, Uint8, Sint16...) to 32 bits. The ABI "
                    "text does not require the upper bits, but clang-compiled code relies on them, "
                    "so a plain 8/16-bit ");
        code(note, "mov");
        plain(note, " may work with one build of the library and fail with another: keep the "
                    "extension.");
    }
    if (sets_vector_count(text)) {
        Vec *note = new_note(arena, &notes);
        code(note, "al");
        plain(note, " = number of vector registers used is part of the variadic call (the callee "
                    "may use it to decide whether to save xmm0-7). It is not optional, even when "
                    "no ");
        code(note, "...");
        plain(note, " argument is passed.");
    }
    Vec *alignment = new_note(arena, &notes);
    plain(alignment,
          "The block assumes rsp is a multiple of 16 before it, so it is aligned at the ");
    code(alignment, "call");
    plain(alignment, " (the ");
    code(alignment, "sub rsp, 8");
    plain(alignment, " before an odd number of pushed arguments keeps it that way). At a "
                     "function's entry rsp is 8 mod 16: one push or ");
    code(alignment, "sub rsp, 8");
    plain(alignment, " in the prologue fixes it.");
    if (str_find(text, STR_LIT("section .bss"), &ignored)) {
        Vec *note = new_note(arena, &notes);
        plain(note, "The ");
        code(note, ".bss");
        plain(note, " labels only stand for the arguments and the result; in a real program the "
                    "values can come from any register, memory or immediate of the right size.");
    }
    return notes;
}
