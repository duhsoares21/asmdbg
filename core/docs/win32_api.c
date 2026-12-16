/*
 * docs/win32_api.c — the Win32 declarations and what is generated from them. See win32_api.h.
 */
#include "docs/win32_api.h"

#include <string.h>

#include "docs/source_page.h"

/* The Windows types these declarations use, as x64 has them. */
static const DocsScalar WINDOWS_TYPES[] = {
    { "BOOL", 4, DOCS_TYPE_INTEGER, true },      { "WINBOOL", 4, DOCS_TYPE_INTEGER, true },
    { "BYTE", 1, DOCS_TYPE_INTEGER, false },     { "WORD", 2, DOCS_TYPE_INTEGER, false },
    { "ATOM", 2, DOCS_TYPE_INTEGER, false },     { "DWORD", 4, DOCS_TYPE_INTEGER, false },
    { "UINT", 4, DOCS_TYPE_INTEGER, false },     { "INT", 4, DOCS_TYPE_INTEGER, true },
    { "LONG", 4, DOCS_TYPE_INTEGER, true },      { "ULONG", 4, DOCS_TYPE_INTEGER, false },
    { "WPARAM", 8, DOCS_TYPE_INTEGER, false },   { "LPARAM", 8, DOCS_TYPE_INTEGER, true },
    { "LRESULT", 8, DOCS_TYPE_INTEGER, true },   { "LONG_PTR", 8, DOCS_TYPE_INTEGER, true },
    { "UINT_PTR", 8, DOCS_TYPE_INTEGER, false }, { "VOID", 0, DOCS_TYPE_VOID, false },
    { "HANDLE", 8, DOCS_TYPE_POINTER, false },   { "HWND", 8, DOCS_TYPE_POINTER, false },
    { "HINSTANCE", 8, DOCS_TYPE_POINTER, false }, { "HMODULE", 8, DOCS_TYPE_POINTER, false },
    { "HMENU", 8, DOCS_TYPE_POINTER, false },    { "HICON", 8, DOCS_TYPE_POINTER, false },
    { "HCURSOR", 8, DOCS_TYPE_POINTER, false },  { "HBRUSH", 8, DOCS_TYPE_POINTER, false },
    { "HDC", 8, DOCS_TYPE_POINTER, false },      { "LPVOID", 8, DOCS_TYPE_POINTER, false },
    { "LPCVOID", 8, DOCS_TYPE_POINTER, false },  { "LPCWSTR", 8, DOCS_TYPE_POINTER, false },
    { "LPWSTR", 8, DOCS_TYPE_POINTER, false },   { "PCWSTR", 8, DOCS_TYPE_POINTER, false },
    { "LPMSG", 8, DOCS_TYPE_POINTER, false },    { "LPPAINTSTRUCT", 8, DOCS_TYPE_POINTER, false },
    { "WNDPROC", 8, DOCS_TYPE_POINTER, false },
};

typedef struct {
    const char *type;
    const char *name;
} Parameter;

/* A function with the parameter names of its page; the list ends at an empty entry. */
typedef struct {
    const char *name;
    const char *return_type;
    Parameter parameters[13];
} Function;

static const Function FUNCTIONS[] = {
    { "RegisterClassExW", "ATOM", { { "const WNDCLASSEXW *", "unnamedParam1" } } },
    { "CreateWindowExW", "HWND",
      { { "DWORD", "dwExStyle" }, { "LPCWSTR", "lpClassName" }, { "LPCWSTR", "lpWindowName" },
        { "DWORD", "dwStyle" }, { "int", "X" }, { "int", "Y" }, { "int", "nWidth" },
        { "int", "nHeight" }, { "HWND", "hWndParent" }, { "HMENU", "hMenu" },
        { "HINSTANCE", "hInstance" }, { "LPVOID", "lpParam" } } },
    { "ShowWindow", "BOOL", { { "HWND", "hWnd" }, { "int", "nCmdShow" } } },
    { "UpdateWindow", "BOOL", { { "HWND", "hWnd" } } },
    { "GetMessageW", "BOOL",
      { { "LPMSG", "lpMsg" }, { "HWND", "hWnd" }, { "UINT", "wMsgFilterMin" },
        { "UINT", "wMsgFilterMax" } } },
    { "TranslateMessage", "BOOL", { { "const MSG *", "lpMsg" } } },
    { "DispatchMessageW", "LRESULT", { { "const MSG *", "lpMsg" } } },
    { "DefWindowProcW", "LRESULT",
      { { "HWND", "hWnd" }, { "UINT", "Msg" }, { "WPARAM", "wParam" }, { "LPARAM", "lParam" } } },
    { "PostQuitMessage", "void", { { "int", "nExitCode" } } },
    { "DestroyWindow", "BOOL", { { "HWND", "hWnd" } } },
    { "GetModuleHandleW", "HMODULE", { { "LPCWSTR", "lpModuleName" } } },
    { "LoadCursorW", "HCURSOR", { { "HINSTANCE", "hInstance" }, { "LPCWSTR", "lpCursorName" } } },
    { "LoadIconW", "HICON", { { "HINSTANCE", "hInstance" }, { "LPCWSTR", "lpIconName" } } },
    { "BeginPaint", "HDC", { { "HWND", "hWnd" }, { "LPPAINTSTRUCT", "lpPaint" } } },
    { "EndPaint", "BOOL", { { "HWND", "hWnd" }, { "const PAINTSTRUCT *", "lpPaint" } } },
    { "SendMessageW", "LRESULT",
      { { "HWND", "hWnd" }, { "UINT", "Msg" }, { "WPARAM", "wParam" }, { "LPARAM", "lParam" } } },
    { "SetWindowTextW", "BOOL", { { "HWND", "hWnd" }, { "LPCWSTR", "lpString" } } },
    { "GetWindowTextW", "int",
      { { "HWND", "hWnd" }, { "LPWSTR", "lpString" }, { "int", "nMaxCount" } } },
    { "MessageBoxW", "int",
      { { "HWND", "hWnd" }, { "LPCWSTR", "lpText" }, { "LPCWSTR", "lpCaption" },
        { "UINT", "uType" } } },
};

typedef struct {
    const char *type;
    const char *name;
    int count;                  /* more than 1: an array */
} Field;

/* A structure with its C tag; the field list ends at an empty entry. */
typedef struct {
    const char *name;
    const char *tag;
    Field fields[13];
} Struct;

static const Struct STRUCTS[] = {
    { "POINT", "tagPOINT", { { "LONG", "x", 1 }, { "LONG", "y", 1 } } },
    { "RECT", "tagRECT",
      { { "LONG", "left", 1 }, { "LONG", "top", 1 }, { "LONG", "right", 1 },
        { "LONG", "bottom", 1 } } },
    { "WNDCLASSEXW", "tagWNDCLASSEXW",
      { { "UINT", "cbSize", 1 }, { "UINT", "style", 1 }, { "WNDPROC", "lpfnWndProc", 1 },
        { "int", "cbClsExtra", 1 }, { "int", "cbWndExtra", 1 }, { "HINSTANCE", "hInstance", 1 },
        { "HICON", "hIcon", 1 }, { "HCURSOR", "hCursor", 1 }, { "HBRUSH", "hbrBackground", 1 },
        { "LPCWSTR", "lpszMenuName", 1 }, { "LPCWSTR", "lpszClassName", 1 },
        { "HICON", "hIconSm", 1 } } },
    /* lPrivate only exists with _MAC */
    { "MSG", "tagMSG",
      { { "HWND", "hwnd", 1 }, { "UINT", "message", 1 }, { "WPARAM", "wParam", 1 },
        { "LPARAM", "lParam", 1 }, { "DWORD", "time", 1 }, { "POINT", "pt", 1 } } },
    { "PAINTSTRUCT", "tagPAINTSTRUCT",
      { { "HDC", "hdc", 1 }, { "BOOL", "fErase", 1 }, { "RECT", "rcPaint", 1 },
        { "BOOL", "fRestore", 1 }, { "BOOL", "fIncUpdate", 1 }, { "BYTE", "rgbReserved", 32 } } },
    { "CREATESTRUCTW", "tagCREATESTRUCTW",
      { { "LPVOID", "lpCreateParams", 1 }, { "HINSTANCE", "hInstance", 1 },
        { "HMENU", "hMenu", 1 }, { "HWND", "hwndParent", 1 }, { "int", "cy", 1 },
        { "int", "cx", 1 }, { "int", "y", 1 }, { "int", "x", 1 }, { "LONG", "style", 1 },
        { "LPCWSTR", "lpszName", 1 }, { "LPCWSTR", "lpszClass", 1 },
        { "DWORD", "dwExStyle", 1 } } },
};

static const char *const CALLBACKS[][2] = {
    { "WNDPROC",
      "typedef LRESULT (CALLBACK *WNDPROC)(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);" },
};

typedef struct {
    const char *name;
    uint32_t value;
} Constant;

static const Constant CONSTANTS[] = {
    { "WM_CREATE", 0x0001 },      { "WM_DESTROY", 0x0002 },    { "WM_PAINT", 0x000F },
    { "WM_CLOSE", 0x0010 },       { "WM_COMMAND", 0x0111 },    { "BN_CLICKED", 0 },
    { "BM_GETCHECK", 0x00F0 },    { "BM_SETCHECK", 0x00F1 },   { "BM_GETSTATE", 0x00F2 },
    { "BM_SETSTATE", 0x00F3 },    { "BM_SETSTYLE", 0x00F4 },   { "BM_CLICK", 0x00F5 },
    { "BM_GETIMAGE", 0x00F6 },    { "BM_SETIMAGE", 0x00F7 },   { "BM_SETDONTCLICK", 0x00F8 },
};

static constexpr size_t FUNCTION_COUNT = sizeof FUNCTIONS / sizeof FUNCTIONS[0];
static constexpr size_t STRUCT_COUNT = sizeof STRUCTS / sizeof STRUCTS[0];
static constexpr size_t CALLBACK_COUNT = sizeof CALLBACKS / sizeof CALLBACKS[0];
static constexpr size_t CONSTANT_COUNT = sizeof CONSTANTS / sizeof CONSTANTS[0];
static constexpr size_t WINDOWS_TYPE_COUNT = sizeof WINDOWS_TYPES / sizeof WINDOWS_TYPES[0];
static constexpr size_t MAX_FIELDS = sizeof STRUCTS[0].fields / sizeof STRUCTS[0].fields[0];
static constexpr size_t MAX_PARAMETERS =
    sizeof FUNCTIONS[0].parameters / sizeof FUNCTIONS[0].parameters[0];

static const Function *find_function(Str name) {
    for (size_t i = 0; i < FUNCTION_COUNT; i++) {
        if (str_equal(name, str_from_cstr(FUNCTIONS[i].name))) {
            return &FUNCTIONS[i];
        }
    }
    return nullptr;
}

static const Struct *find_struct(Str name) {
    for (size_t i = 0; i < STRUCT_COUNT; i++) {
        if (str_equal(name, str_from_cstr(STRUCTS[i].name))) {
            return &STRUCTS[i];
        }
    }
    return nullptr;
}

static size_t field_count(const Struct *record) {
    size_t count = 0;
    while (count < MAX_FIELDS && record->fields[count].type != nullptr) {
        count += 1;
    }
    return count;
}

static size_t parameter_count(const Function *function) {
    size_t count = 0;
    while (count < MAX_PARAMETERS && function->parameters[count].type != nullptr) {
        count += 1;
    }
    return count;
}

static void append_padded(StrBuilder *out, Str text, size_t width) {
    str_builder_append(out, text);
    for (size_t i = text.length; i < width; i++) {
        str_builder_append_char(out, ' ');
    }
}

/* "typedef struct tagPOINT {\n    LONG x;\n    LONG y;\n} POINT;", the types in a column. */
static Str struct_c(Arena *arena, const Struct *record) {
    size_t count = field_count(record);
    size_t width = 0;
    for (size_t i = 0; i < count; i++) {
        size_t length = strlen(record->fields[i].type);
        width = length > width ? length : width;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_format(&out, "typedef struct %s {\n", record->tag);
    for (size_t i = 0; i < count; i++) {
        const Field *field = &record->fields[i];
        str_builder_append(&out, STR_LIT("    "));
        append_padded(&out, str_from_cstr(field->type), width);
        str_builder_append_format(&out, " %s", field->name);
        if (field->count > 1) {
            str_builder_append_format(&out, "[%d]", field->count);
        }
        str_builder_append(&out, STR_LIT(";\n"));
    }
    str_builder_append_format(&out, "} %s;", record->name);
    return str_builder_result(&out);
}

void docs_win32_types(DocsTypes *types, Arena *arena) {
    docs_types_init(types, arena, WINDOWS_TYPES, WINDOWS_TYPE_COUNT);
    for (size_t i = 0; i < STRUCT_COUNT; i++) {
        docs_types_add_code(types, struct_c(arena, &STRUCTS[i]));
    }
}

/* One parameter as declared: "HWND hWnd", "const MSG *lpMsg". */
static void append_parameter(StrBuilder *out, const Parameter *parameter) {
    Str type = str_from_cstr(parameter->type);
    bool is_pointer = str_ends_with(type, STR_LIT("*"));
    str_builder_append_format(out, "%s%s%s", parameter->type, is_pointer ? "" : " ",
                              parameter->name);
}

bool docs_win32_function(Arena *arena, Str name, DocsPrototype *prototype, Str *syntax) {
    const Function *function = find_function(name);
    if (function == nullptr) {
        return false;
    }
    size_t count = parameter_count(function);
    *prototype = (DocsPrototype){
        .return_type = str_from_cstr(function->return_type),
        .name = str_from_cstr(function->name),
    };
    vec_init(&prototype->parameters, arena, sizeof(DocsParameter));
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_format(&out, "%s %s(%s", function->return_type, function->name,
                              count > 2 ? "\n" : "");
    for (size_t i = 0; i < count; i++) {
        const Parameter *parameter = &function->parameters[i];
        *(DocsParameter *)vec_push(&prototype->parameters) = (DocsParameter){
            str_from_cstr(parameter->type), str_from_cstr(parameter->name),
        };
        if (i > 0) {
            str_builder_append(&out, count > 2 ? STR_LIT(",\n") : STR_LIT(", "));
        }
        if (count > 2) {
            str_builder_append(&out, STR_LIT("    "));
        }
        append_parameter(&out, parameter);
    }
    str_builder_append(&out, count > 2 ? STR_LIT("\n);") : STR_LIT(");"));
    *syntax = str_builder_result(&out);
    return true;
}

/* The directive that reserves one item of `size` bytes; nullptr for other sizes. */
static const char *reserve_unit(size_t size) {
    switch (size) {
    case 1: return "resb";
    case 2: return "resw";
    case 4: return "resd";
    case 8: return "resq";
    default: return nullptr;
    }
}

/* The NASM struc: the fields in order, each as resb/resw/resd/resq (resb for a nested
   structure), with unnamed "resb N" lines for the padding x64 alignment puts between fields
   and at the end. */
static Str struc_nasm(Arena *arena, const Struct *record, DocsTypes *types) {
    typedef struct {
        Str label;
        Str directive;
    } Row;
    Vec rows;
    vec_init(&rows, arena, sizeof(Row));
    size_t offset = 0;
    size_t count = field_count(record);
    for (size_t i = 0; i < count; i++) {
        const Field *field = &record->fields[i];
        const DocsType *type = docs_types_resolve(types, str_from_cstr(field->type));
        if (offset % type->alignment != 0) {
            size_t padding = type->alignment - offset % type->alignment;
            *(Row *)vec_push(&rows) = (Row){ STR_LIT(""), str_format(arena, "resb %zu", padding) };
            offset += padding;
        }
        size_t size = type->size * (size_t)field->count;
        const char *unit = type->kind != DOCS_TYPE_STRUCT ? reserve_unit(type->size) : nullptr;
        Str directive = unit != nullptr ? str_format(arena, "%s %d", unit, field->count)
                                        : str_format(arena, "resb %zu", size);
        *(Row *)vec_push(&rows) = (Row){ str_format(arena, ".%s:", field->name), directive };
        offset += size;
    }
    const DocsType *whole = docs_types_resolve(types, str_from_cstr(record->name));
    if (offset < whole->size) {
        *(Row *)vec_push(&rows) =
            (Row){ STR_LIT(""), str_format(arena, "resb %zu", whole->size - offset) };
    }
    size_t width = 0;
    for (size_t i = 0; i < rows.count; i++) {
        size_t length = ((Row *)vec_at(&rows, i))->label.length;
        width = length > width ? length : width;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_format(&out, "struc %s\n", record->name);
    for (size_t i = 0; i < rows.count; i++) {
        const Row *row = vec_at(&rows, i);
        str_builder_append(&out, STR_LIT("    "));
        append_padded(&out, row->label, width + 1);
        str_builder_append(&out, row->directive);
        str_builder_append_char(&out, '\n');
    }
    str_builder_append(&out, STR_LIT("endstruc"));
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ notes */

static void add_span(Vec *note, Str text, DocsFormat format, const char *link) {
    *(DocsSpan *)vec_push(note) = (DocsSpan){ text, format, str_from_cstr(link) };
}

static void plain(Vec *note, const char *text) {
    add_span(note, str_from_cstr(text), DOCS_FORMAT_PLAIN, "");
}

static void code(Vec *note, const char *text) {
    add_span(note, str_from_cstr(text), DOCS_FORMAT_CODE, "");
}

static Vec *new_note(Arena *arena, Vec *notes) {
    Vec *note = vec_push(notes);
    vec_init(note, arena, sizeof(DocsSpan));
    return note;
}

static Vec struct_notes(Arena *arena, const Struct *record) {
    Vec notes;
    vec_init(&notes, arena, sizeof(Vec));
    Vec *note = new_note(arena, &notes);
    plain(note, "NASM has no Windows headers: the ");
    code(note, "struc");
    plain(note, " gives the field offsets (for example ");
    add_span(note, str_format(arena, "%s.%s", record->name, record->fields[1].name),
             DOCS_FORMAT_CODE, "");
    plain(note, ") and the total size (");
    add_span(note, str_format(arena, "%s_size", record->name), DOCS_FORMAT_CODE, "");
    plain(note, "). The unnamed ");
    code(note, "resb");
    plain(note, " lines are the x64 alignment padding the C compiler inserts; they are required "
                "for the offsets to match. Use ");
    code(note, "istruc");
    plain(note, "/");
    code(note, "at");
    plain(note, " to fill a static instance. See NASM ");
    add_span(note, STR_LIT("6.14"), DOCS_FORMAT_PLAIN, "nasm/6.14");
    plain(note, ".");
    return notes;
}

bool docs_win32_struct(Arena *arena, Str name, DocsTypes *types, Str *c_text, Str *nasm,
                       Vec *notes) {
    const Struct *record = find_struct(name);
    if (record == nullptr) {
        return false;
    }
    *c_text = struct_c(arena, record);
    *nasm = struc_nasm(arena, record, types);
    *notes = struct_notes(arena, record);
    return true;
}

Str docs_win32_callback(Str name) {
    for (size_t i = 0; i < CALLBACK_COUNT; i++) {
        if (str_equal(name, str_from_cstr(CALLBACKS[i][0]))) {
            return str_from_cstr(CALLBACKS[i][1]);
        }
    }
    return STR_LIT("");
}

bool docs_win32_constant(Str name, uint32_t *value) {
    for (size_t i = 0; i < CONSTANT_COUNT; i++) {
        if (str_equal(name, str_from_cstr(CONSTANTS[i].name))) {
            *value = CONSTANTS[i].value;
            return true;
        }
    }
    return false;
}

static bool contains(Str text, const char *needle) {
    size_t ignored;
    return str_find(text, str_from_cstr(needle), &ignored);
}

/* The word after the first "__imp_" (__imp_(\w+)). */
static Str imported_name(Str text) {
    size_t at;
    if (!str_find(text, STR_LIT("__imp_"), &at)) {
        return STR_LIT("");
    }
    size_t start = at + 6;
    size_t end = start;
    while (end < text.length && str_is_word_char(text.data[end])) {
        end += 1;
    }
    return str_slice(text, start, end);
}

/* "sub rsp, " followed by a digit (sub rsp, \d+). */
static bool reserves_stack(Str text) {
    static const char SUB[] = "sub rsp, ";
    for (size_t at = 0; at + strlen(SUB) < text.length; at++) {
        char next = text.data[at + strlen(SUB)];
        if (str_starts_with(str_slice(text, at, text.length), STR_LIT(SUB)) && next >= '0'
            && next <= '9') {
            return true;
        }
    }
    return false;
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

/* "movq REG, xmm" with REG an argument register (movq (rcx|rdx|r8|r9), xmm). */
static bool copies_float_to_integer_register(Str text) {
    return contains(text, "movq rcx, xmm") || contains(text, "movq rdx, xmm")
           || contains(text, "movq r8, xmm") || contains(text, "movq r9, xmm");
}

Vec docs_win32_call_notes(Arena *arena, Str nasm) {
    Vec notes;
    vec_init(&notes, arena, sizeof(Vec));
    if (contains(nasm, "__imp_")) {
        Str name = imported_name(nasm);
        Vec *note = new_note(arena, &notes);
        add_span(note, str_format(arena, "call [rel __imp_%.*s]", STR_PRINT(name)),
                 DOCS_FORMAT_CODE, "");
        plain(note, " calls through the import address table. With the import library "
                    "(user32.lib / libuser32.a), a plain ");
        add_span(note, str_format(arena, "extern %.*s", STR_PRINT(name)), DOCS_FORMAT_CODE, "");
        plain(note, " + ");
        add_span(note, str_format(arena, "call %.*s", STR_PRINT(name)), DOCS_FORMAT_CODE, "");
        plain(note, " also links: the linker adds a small stub that does the same indirect jump; ");
        code(note, "__imp_");
        plain(note, " just skips that extra jump.");
    }
    if (reserves_stack(nasm)) {
        Vec *note = new_note(arena, &notes);
        plain(note, "The 32 bytes of shadow space (");
        code(note, "sub rsp");
        plain(note, ") are required even when the function has fewer than 4 arguments: the callee "
                    "may store rcx, rdx, r8 and r9 there. Arguments 5 and up go above them, at ");
        code(note, "[rsp+32]");
        plain(note, ", ");
        code(note, "[rsp+40]");
        plain(note, "...");
        note = new_note(arena, &notes);
        plain(note, "The block assumes rsp is a multiple of 16 before it (the frame size keeps "
                    "that alignment at the ");
        code(note, "call");
        plain(note, "). At a function's entry rsp is 8 mod 16, so a function usually reserves 40 "
                    "(32 + 8) or pushes one register in its prologue.");
    }
    if (str_starts_with(nasm, STR_LIT("default rel"))) {
        Vec *note = new_note(arena, &notes);
        code(note, "default rel");
        plain(note, " makes ");
        code(note, "[label]");
        plain(note, " RIP-relative. Without it the address is a 32-bit absolute value, which the "
                    "linker rejects at the default x64 image base (");
        code(note, "relocation truncated to fit: IMAGE_REL_AMD64_ADDR32");
        plain(note, "); it only links when the image is placed below 2 GB (e.g. ");
        code(note, "--image-base=0x400000");
        plain(note, "). See NASM ");
        add_span(note, STR_LIT("8.2"), DOCS_FORMAT_PLAIN, "nasm/8.2");
        plain(note, ".");
    }
    if (has_whole_word(nasm, STR_LIT("movzx")) || has_whole_word(nasm, STR_LIT("movsx"))) {
        Vec *note = new_note(arena, &notes);
        code(note, "movzx");
        plain(note, "/");
        code(note, "movsx");
        plain(note, " fill the whole register for an argument narrower than 32 bits. The Microsoft "
                    "x64 convention does not require it (the callee ignores the upper bits), so a "
                    "plain 8/16-bit load also works; the extension does no harm.");
    }
    if (copies_float_to_integer_register(nasm)) {
        Vec *note = new_note(arena, &notes);
        plain(note, "In a variadic call a float/double argument also goes in the matching integer "
                    "register (the ");
        code(note, "movq");
        plain(note, " after the loads); it is not optional there.");
    }
    if (contains(nasm, "section .bss")) {
        Vec *note = new_note(arena, &notes);
        plain(note, "The ");
        code(note, ".bss");
        plain(note, " labels only stand for the arguments and the result; in a real program the "
                    "values can come from any register, memory or immediate of the right size.");
    }
    return notes;
}

Vec docs_win32_constant_notes(Arena *arena) {
    Vec notes;
    vec_init(&notes, arena, sizeof(Vec));
    Vec *note = new_note(arena, &notes);
    plain(note, "NASM has no ");
    code(note, "windows.h");
    plain(note, ": define the constant yourself with ");
    code(note, "equ");
    plain(note, " (or ");
    code(note, "%define");
    plain(note, "). See NASM ");
    add_span(note, STR_LIT("3.2.4"), DOCS_FORMAT_PLAIN, "nasm/3.2#section-3.2.4");
    plain(note, ".");
    return notes;
}
