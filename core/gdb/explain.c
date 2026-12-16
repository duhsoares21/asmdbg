/*
 * gdb/explain.c — the crash explanation. See explain.h.
 */
#include "gdb/explain.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "analysis/program.h"
#include "analysis/prototypes.h"
#include "analysis/regset.h"
#include "analysis/values.h"
#include "base/file.h"
#include "gdb/c_crash.h"
#include "nasm/registers.h"

/* SSE/AVX instructions that fault on an address not aligned to 16 (32) bytes. */
static const char *const ALIGNED_16[] = {
    "movaps", "movapd", "movdqa", "movntps", "movntpd", "movntdq", "movntdqa", "fxsave",
    "fxrstor", "fxsave64", "fxrstor64", "cmpxchg16b", "addps", "subps", "mulps", "divps",
    "andps", "orps", "xorps", "andpd", "orpd", "xorpd", "paddd", "pand", "por", "pxor",
    "pshufd", "punpckldq",
};
static const char *const ALIGNED_32[] = { "vmovaps", "vmovapd", "vmovdqa", "vmovntps",
                                          "vmovntdq" };
static const char *const SYSTEM_FOLDERS[] = { "\\windows\\system32", "\\windows\\syswow64",
                                              "/lib", "/usr/lib" };

static bool is_listed(Str word, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (str_equal(word, str_from_cstr(list[i]))) {
            return true;
        }
    }
    return false;
}

static bool contains(Str text, Str needle) {
    size_t at;
    return str_find(text, needle, &at);
}

/* The inside of the first [...] of the instruction. */
static bool memory_operand(Str instruction, Str *inside) {
    size_t open;
    if (!str_find(instruction, STR_LIT("["), &open)) {
        return false;
    }
    size_t close = open + 1;
    while (close < instruction.length && instruction.data[close] != ']') {
        close += 1;
    }
    if (close == instruction.length || close == open + 1) {
        return false;
    }
    *inside = str_slice(instruction, open + 1, close);
    return true;
}

/* A number as Python's int(text, 0) reads it: decimal without leading zeros, 0x, 0o, 0b. */
static bool python_int(Str text, uint64_t *value) {
    int base = 10;
    size_t at = 0;
    if (text.length > 2 && text.data[0] == '0') {
        char kind = (char)(text.data[1] | 0x20);
        base = kind == 'x' ? 16 : kind == 'o' ? 8 : kind == 'b' ? 2 : 0;
        at = 2;
    } else if (text.length > 1 && text.data[0] == '0') {
        base = 0;
    }
    if (base == 0 || at == text.length) {
        return false;
    }
    uint64_t result = 0;
    for (size_t i = at; i < text.length; i++) {
        char c = text.data[i];
        int digit = c >= '0' && c <= '9' ? c - '0'
                    : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : 99;
        if (digit >= base) {
            return false;
        }
        result = result * (uint64_t)base + (uint64_t)digit;
    }
    *value = result;
    return true;
}

bool gdb_effective_address(Str instruction, const Vec *registers, uint64_t *address) {
    Str inside;
    if (!memory_operand(instruction, &inside)) {
        return false;
    }
    char compact[256];
    size_t length = 0;
    for (size_t i = 0; i < inside.length && length < sizeof compact; i++) {
        if (inside.data[i] != ' ') {
            compact[length++] = inside.data[i];
        }
    }
    Str expression = { compact, length };
    uint64_t total = 0;
    size_t at = 0;
    while (at < expression.length) {
        bool negative = false;
        if (expression.data[at] == '+' || expression.data[at] == '-') {
            negative = expression.data[at] == '-';
            at += 1;
        }
        size_t start = at;
        while (at < expression.length && expression.data[at] != '+' && expression.data[at] != '-') {
            at += 1;
        }
        if (at == start) {
            continue;                   /* "+-": the regular expression skips the sign */
        }
        Str term = str_slice(expression, start, at);
        char name[32];
        uint64_t value;
        uint64_t part;
        size_t star;
        if (str_find(term, STR_LIT("*"), &star)) {
            Str a = str_slice(term, 0, star);
            Str b = str_slice(term, star + 1, term.length);
            snprintf(name, sizeof name, "%.*s", STR_PRINT(a));
            Str reg = a;
            Str scale = b;
            if (!gdb_register_value(registers, name, &value)) {
                reg = b;
                scale = a;
            }
            snprintf(name, sizeof name, "%.*s", STR_PRINT(reg));
            uint64_t factor;
            if (!gdb_register_value(registers, name, &value) || !python_int(scale, &factor)) {
                return false;
            }
            part = value * factor;
        } else {
            snprintf(name, sizeof name, "%.*s", STR_PRINT(term));
            if (gdb_register_value(registers, name, &value)) {
                part = value;
            } else if (str_equal(term, STR_LIT("rip")) || !python_int(term, &part)) {
                return false;
            }
        }
        total = negative ? total - part : total + part;
    }
    *address = total;
    return true;
}

/* ------------------------------------------------------------------ the parts */

[[gnu::format(gnu_printf, 3, 4)]]
static void add_line(Arena *arena, GdbExplanation *explanation, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    char buffer[2048];
    int length = vsnprintf(buffer, sizeof buffer, format, arguments);
    va_end(arguments);
    size_t size = length < 0 ? 0 : (size_t)length < sizeof buffer ? (size_t)length : sizeof buffer - 1;
    *(Str *)vec_push(&explanation->lines) = str_copy(arena, (Str){ buffer, size });
}

/* Where the base register of the faulting access got its value, from the value analysis. */
static bool pointer_origin(GdbSession *session, Arena *arena, const NasmSourceLine *line,
                           Str instruction, Str *text) {
    const GdbAnalysis *analysis = gdb_session_analysis(session);
    Str inside;
    if (analysis == nullptr || !memory_operand(instruction, &inside)) {
        return false;
    }
    size_t at = 0;
    while (at < inside.length && str_is_space(inside.data[at])) {
        at += 1;
    }
    size_t start = at;
    while (at < inside.length && ((inside.data[at] >= 'a' && inside.data[at] <= 'z')
                                  || (inside.data[at] >= '0' && inside.data[at] <= '9'))) {
        at += 1;
    }
    Str reg = str_slice(inside, start, at);
    if (reg.length == 0 || str_equal(reg, STR_LIT("rsp")) || str_equal(reg, STR_LIT("rbp"))
        || str_equal(reg, STR_LIT("rip"))) {
        return false;
    }
    NasmRegister found;
    int family = nasm_register_find(reg, &found) ? regset_family(&found) : REG_NONE;
    const Program *program = &analysis->program;
    Prototypes prototypes;
    values_load_prototypes(program, &prototypes);
    ValueOrigin origin;
    if (!values_origin(program, &prototypes, (size_t)line->unit, (size_t)line->statement, family,
                       &origin)) {
        return false;
    }
    if (!origin.has_site) {
        Str kind = origin.kind.length > 0 ? origin.kind : STR_LIT("?");
        *text = str_format(arena, "%.*s: valor sem origem rastreavel nesta funcao (%.*s)",
                           STR_PRINT(reg), STR_PRINT(kind));
        return true;
    }
    NasmPosition site = program_site(program, origin.site_unit, origin.site_statement);
    const NasmStatement *statement = program_statement(program, origin.site_unit,
                                                       origin.site_statement);
    Str kind = str_equal(origin.kind, STR_LIT("ret"))    ? STR_LIT("retorno de call")
               : str_equal(origin.kind, STR_LIT("load")) ? STR_LIT("lido da memoria")
               : str_equal(origin.kind, STR_LIT("clob")) ? STR_LIT("destruido por call")
               : str_equal(origin.kind, STR_LIT("addr")) ? STR_LIT("endereco de simbolo")
                                                          : STR_LIT("definido");
    *text = str_format(arena, "%.*s veio de %.*s:%d (%.*s) - %.*s", STR_PRINT(reg),
                       STR_PRINT(file_name_of(site.file)), site.line,
                       STR_PRINT(str_trim(statement->line->text)), STR_PRINT(kind));
    return true;
}

static bool is_chain_rule(const Finding *finding) {
    Str id = str_from_cstr(finding->rule->id);
    return str_starts_with(id, STR_LIT("STK")) || str_starts_with(id, STR_LIT("ABI"))
           || str_starts_with(id, STR_LIT("PRT")) || str_starts_with(id, STR_LIT("MEM"));
}

/* Static findings at the .asm lines of the call chain. */
static void add_findings(GdbSession *session, Arena *arena, GdbExplanation *explanation) {
    const GdbAnalysis *analysis = gdb_session_analysis(session);
    vec_init(&explanation->related_findings, arena, sizeof(const Finding *));
    if (analysis == nullptr) {
        return;
    }
    Str root = session->project->root;
    for (size_t i = 0; i < analysis->findings.count; i++) {
        const Finding *finding = *(const Finding **)vec_at(&analysis->findings, i);
        if (!is_chain_rule(finding)) {
            continue;
        }
        Str path = file_full_path(arena, file_join(arena, root, finding->location.file));
        bool on_chain = false;
        for (size_t f = 0; f < explanation->frames.count && !on_chain; f++) {
            const GdbFrame *frame = vec_at(&explanation->frames, f);
            on_chain = frame->asm_line != nullptr && frame->asm_line->line == finding->location.line
                       && file_same_path(frame->asm_line->file, path);
        }
        if (on_chain) {
            *(const Finding **)vec_push(&explanation->related_findings) = finding;
        }
    }
    for (size_t i = 0; i < explanation->related_findings.count; i++) {
        const Finding *finding = *(const Finding **)vec_at(&explanation->related_findings, i);
        add_line(arena, explanation, "o analisador estatico ja apontava %s em %.*s:%d: %.*s",
                 finding->rule->id, STR_PRINT(finding->location.file), finding->location.line,
                 STR_PRINT(finding->message));
        if (finding->chain.count > 0) {
            StrBuilder chain;
            str_builder_init(&chain, arena);
            for (size_t c = 0; c < finding->chain.count; c++) {
                if (c > 0) {
                    str_builder_append(&chain, STR_LIT(" -> "));
                }
                str_builder_append(&chain, *(Str *)vec_at(&finding->chain, c));
            }
            Str text = str_builder_result(&chain);
            add_line(arena, explanation, "    cadeia: %.*s", STR_PRINT(text));
        }
        if (finding->has_origin) {
            add_line(arena, explanation, "    origem: %.*s:%d", STR_PRINT(finding->origin.file),
                     finding->origin.line);
        }
    }
}

static bool is_system_library(Arena *arena, Str path) {
    Str lowered = str_lower(arena, path);
    char *backslashed = (char *)str_copy(arena, lowered).data;
    for (size_t i = 0; i < lowered.length; i++) {
        if (backslashed[i] == '/') {
            backslashed[i] = '\\';
        }
    }
    Str normalized = { backslashed, lowered.length };
    for (size_t i = 0; i < sizeof SYSTEM_FOLDERS / sizeof SYSTEM_FOLDERS[0]; i++) {
        Str folder = str_from_cstr(SYSTEM_FOLDERS[i]);
        if (contains(normalized, folder) || contains(path, folder)) {
            return true;
        }
    }
    return false;
}

static int compare_paths(const void *a, const void *b) {
    const Str *x = a;
    const Str *y = b;
    size_t common = x->length < y->length ? x->length : y->length;
    int order = memcmp(x->data, y->data, common);
    return order != 0 ? order : (x->length > y->length) - (x->length < y->length);
}

/* The same DLL name loaded from different paths, and DLLs outside the system folders. */
static void add_libraries(GdbSession *session, Arena *arena, GdbExplanation *explanation) {
    Vec libraries = gdb_session_libraries(session, arena);
    vec_init(&explanation->libraries, arena, sizeof(Str));
    for (size_t i = 0; i < libraries.count; i++) {
        *(Str *)vec_push(&explanation->libraries) = ((GdbLibrary *)vec_at(&libraries, i))->path;
    }
    const Vec *paths = &explanation->libraries;
    bool has_header = false;
    for (size_t i = 0; i < paths->count; i++) {
        Str name = str_lower(arena, file_name_of(*(Str *)vec_at(paths, i)));
        bool is_first = true;
        for (size_t j = 0; j < i && is_first; j++) {
            is_first = !str_equal(str_lower(arena, file_name_of(*(Str *)vec_at(paths, j))), name);
        }
        if (!is_first) {
            continue;
        }
        Vec distinct;
        vec_init(&distinct, arena, sizeof(Str));
        for (size_t j = i; j < paths->count; j++) {
            Str path = *(Str *)vec_at(paths, j);
            bool is_new = str_equal(str_lower(arena, file_name_of(path)), name);
            for (size_t k = 0; k < distinct.count && is_new; k++) {
                is_new = !str_equal(*(Str *)vec_at(&distinct, k), path);
            }
            if (is_new) {
                *(Str *)vec_push(&distinct) = path;
            }
        }
        if (distinct.count < 2) {
            continue;
        }
        if (!has_header) {
            add_line(arena, explanation, "DLLs com mesmo nome carregadas de caminhos diferentes:");
            has_header = true;
        }
        qsort(distinct.items, distinct.count, sizeof(Str), compare_paths);
        StrBuilder joined;
        str_builder_init(&joined, arena);
        for (size_t k = 0; k < distinct.count; k++) {
            if (k > 0) {
                str_builder_append(&joined, STR_LIT(" | "));
            }
            str_builder_append(&joined, *(Str *)vec_at(&distinct, k));
        }
        Str text = str_builder_result(&joined);
        add_line(arena, explanation, "  %.*s: %.*s", STR_PRINT(file_name_of(*(Str *)vec_at(paths, i))),
                 STR_PRINT(text));
    }
    bool has_odd = false;
    for (size_t i = 0; i < paths->count; i++) {
        Str path = *(Str *)vec_at(paths, i);
        if (is_system_library(arena, path)) {
            continue;
        }
        if (!has_odd) {
            add_line(arena, explanation,
                     "DLLs fora das pastas do sistema (confira se vieram de onde deviam):");
            has_odd = true;
        }
        add_line(arena, explanation, "  %.*s", STR_PRINT(path));
    }
}

/* ------------------------------------------------------------------ the explanation */

static void explain_cause(GdbExplanation *explanation, Arena *arena, Str mnemonic) {
    uint64_t address = explanation->effective_address;
    int need = is_listed(mnemonic, ALIGNED_32, sizeof ALIGNED_32 / sizeof ALIGNED_32[0]) ? 32
               : is_listed(mnemonic, ALIGNED_16, sizeof ALIGNED_16 / sizeof ALIGNED_16[0]) ? 16 : 0;
    if (need != 0 && explanation->has_effective_address && address % (uint64_t)need != 0) {
        explanation->cause = STR_LIT("misaligned-sse");
        add_line(arena, explanation,
                 "causa: '%.*s' exige endereco alinhado em %d bytes; o endereco esta %llu mod %d.",
                 STR_PRINT(mnemonic), need, (unsigned long long)(address % (uint64_t)need), need);
        Str inside;
        if (memory_operand(explanation->instruction, &inside)
            && (contains(inside, STR_LIT("rsp")) || contains(inside, STR_LIT("rbp")))) {
            add_line(arena, explanation, "o endereco e relativo a pilha: a funcao foi chamada com RSP "
                                         "desalinhado (a ABI exige RSP = 0 mod 16 no momento do call).");
            for (size_t f = 1; f < explanation->frames.count; f++) {
                const GdbFrame *frame = vec_at(&explanation->frames, f);
                if (frame->asm_line == nullptr) {
                    continue;
                }
                Str where = gdb_frame_where(arena, frame);
                Str function = frame->function.length > 0 ? frame->function : STR_LIT("None");
                add_line(arena, explanation, "call desalinhado provavel: %.*s (%.*s) em %.*s",
                         STR_PRINT(where), STR_PRINT(frame->asm_line->text), STR_PRINT(function));
                break;
            }
        }
    } else if (explanation->has_effective_address && address < 0x10000) {
        explanation->cause = STR_LIT("null-pointer");
        add_line(arena, explanation,
                 "causa: acesso a endereco quase nulo (ponteiro NULL ou nao inicializado).");
    } else if (explanation->has_effective_address) {
        explanation->cause = STR_LIT("bad-pointer");
        add_line(arena, explanation, "causa: acesso a endereco nao mapeado/invalido.");
    } else {
        explanation->cause = STR_LIT("unknown");
    }
}

bool gdb_explain(GdbSession *session, Arena *arena, const GdbStop *stop,
                 GdbExplanation *explanation, Error *error) {
    *explanation = (GdbExplanation){ 0 };
    vec_init(&explanation->lines, arena, sizeof(Str));
    Vec registers;
    if (!gdb_session_registers(session, arena, &registers, error)) {
        return false;
    }
    uint64_t pc = stop->address;
    bool has_pc = stop->has_address || gdb_register_value(&registers, "rip", &pc);
    Str instruction = { 0 };
    bool has_instruction = has_pc && gdb_session_instruction_at(session, arena, pc, &instruction);
    Str signal = stop->signal.length > 0
                     ? str_format(arena, "%.*s (%.*s)", STR_PRINT(stop->signal),
                                  STR_PRINT(stop->meaning.length > 0 ? stop->meaning
                                                                     : STR_LIT("None")))
                     : stop->reason;
    explanation->title = has_pc ? str_format(arena, "O programa parou: %.*s em 0x%llx",
                                             STR_PRINT(signal), (unsigned long long)pc)
                                : str_format(arena, "O programa parou: %.*s", STR_PRINT(signal));
    explanation->has_address = has_pc;
    explanation->address = pc;
    explanation->instruction = instruction;

    GdbLibrary library;
    bool in_library = has_pc && gdb_session_library_of(session, arena, pc, &library);
    const NasmSourceLine *line = has_pc ? gdb_session_asm_line(session, pc) : nullptr;
    Str where = line != nullptr ? str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(line->file)),
                                             line->line)
                : stop->function.length > 0 ? stop->function : STR_LIT("?");
    if (in_library) {
        where = str_format(arena, "%.*s dentro de %.*s", STR_PRINT(where),
                           STR_PRINT(file_name_of(library.path)));
    }
    Str shown = has_instruction && instruction.length > 0 ? instruction : STR_LIT("?");
    add_line(arena, explanation, "instrucao: %.*s  [%.*s]", STR_PRINT(shown), STR_PRINT(where));
    uint64_t rsp;
    if (gdb_register_value(&registers, "rsp", &rsp)) {
        add_line(arena, explanation, "RSP = 0x%llx (%llu mod 16)", (unsigned long long)rsp,
                 (unsigned long long)(rsp % 16));
    }
    Str mnemonic = { 0 };
    if (has_instruction) {
        size_t end = 0;
        while (end < instruction.length && !str_is_space(instruction.data[end])) {
            end += 1;
        }
        mnemonic = str_lower(arena, str_slice(instruction, 0, end));
        explanation->has_effective_address =
            gdb_effective_address(instruction, &registers, &explanation->effective_address);
    }
    if (explanation->has_effective_address) {
        uint64_t address = explanation->effective_address;
        add_line(arena, explanation, "endereco acessado: 0x%llx (%llu mod 16)",
                 (unsigned long long)address, (unsigned long long)(address % 16));
    }
    if (!gdb_session_full_backtrace(session, arena, 64, &explanation->frames, error)) {
        return false;
    }
    explain_cause(explanation, arena, mnemonic);
    Str origin;
    if (line != nullptr && has_instruction && instruction.length > 0
        && pointer_origin(session, arena, line, instruction, &origin)) {
        *(Str *)vec_push(&explanation->lines) = origin;
    }
    gdb_explain_c(session, arena, stop, explanation);
    add_findings(session, arena, explanation);
    add_line(arena, explanation, "pilha de chamadas:");
    for (size_t f = 0; f < explanation->frames.count; f++) {
        const GdbFrame *frame = vec_at(&explanation->frames, f);
        Str function = frame->function.length > 0 ? frame->function : STR_LIT("??");
        Str at = gdb_frame_where(arena, frame);
        add_line(arena, explanation, "  #%d 0x%llx %.*s em %.*s", frame->level,
                 (unsigned long long)frame->address, STR_PRINT(function), STR_PRINT(at));
    }
    add_libraries(session, arena, explanation);
    return true;
}

Str gdb_explanation_text(Arena *arena, const GdbExplanation *explanation) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, explanation->title);
    for (size_t i = 0; i < explanation->lines.count; i++) {
        str_builder_append(&text, STR_LIT("\n  "));
        str_builder_append(&text, *(Str *)vec_at(&explanation->lines, i));
    }
    str_builder_append_char(&text, '\n');
    return str_builder_result(&text);
}

bool gdb_needs_alignment16(Arena *arena, Str instruction) {
    size_t start = 0;
    while (start < instruction.length && str_is_space(instruction.data[start])) {
        start += 1;
    }
    size_t end = start;
    while (end < instruction.length && !str_is_space(instruction.data[end])) {
        end += 1;
    }
    Str mnemonic = str_lower(arena, str_slice(instruction, start, end));
    return is_listed(mnemonic, ALIGNED_16, sizeof ALIGNED_16 / sizeof ALIGNED_16[0]);
}
