/*
 * base/process.c — CreateProcessW, pipes and the command-line quoting rules of Windows.
 *
 * Windows passes a child one command-line string, not a list of arguments; the child's C
 * runtime splits it again. So the arguments have to be joined with the quoting that the
 * splitter undoes exactly, or a path with spaces or a trailing backslash arrives broken.
 * append_quoted_argument implements those rules.
 *
 * process_run reads the child's two output pipes in turns instead of using a thread per
 * pipe: it asks each pipe how much is waiting (PeekNamedPipe), reads that, and naps for a
 * millisecond when both are empty. Reading both is necessary because a child that fills one
 * pipe's buffer stops until somebody empties it; reading only stdout to the end while the
 * child blocks writing stderr would hang both programs.
 */
#include "base/process.h"

#include <windows.h>

#include "base/file.h"
#include "base/win32.h"

/*
 * Quoting rules of the Microsoft C runtime ("Parsing C command-line arguments"): inside
 * quotes, backslashes are literal unless they come before a quote; there, 2n backslashes
 * become n, and 2n+1 backslashes followed by a quote become n backslashes and a literal
 * quote. So each run of backslashes is doubled when a quote, or the closing quote, follows.
 */
static void append_quoted_argument(StrBuilder *command_line, Str argument) {
    bool needs_quotes = argument.length == 0;
    for (size_t i = 0; i < argument.length; i++) {
        char c = argument.data[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '"') {
            needs_quotes = true;
        }
    }
    if (!needs_quotes) {
        str_builder_append(command_line, argument);
        return;
    }

    str_builder_append_char(command_line, '"');
    size_t backslashes = 0;
    for (size_t i = 0; i < argument.length; i++) {
        char c = argument.data[i];
        if (c == '\\') {
            backslashes++;
            continue;
        }
        size_t copies = c == '"' ? backslashes * 2 + 1 : backslashes;
        for (size_t j = 0; j < copies; j++) {
            str_builder_append_char(command_line, '\\');
        }
        str_builder_append_char(command_line, c);
        backslashes = 0;
    }
    for (size_t j = 0; j < backslashes * 2; j++) {
        str_builder_append_char(command_line, '\\');
    }
    str_builder_append_char(command_line, '"');
}

static wchar_t *build_command_line(Arena *arena, const ProcessCommand *command) {
    StrBuilder command_line;
    str_builder_init(&command_line, arena);
    append_quoted_argument(&command_line, command->program);
    for (size_t i = 0; i < command->argument_count; i++) {
        str_builder_append_char(&command_line, ' ');
        append_quoted_argument(&command_line, command->arguments[i]);
    }
    return win32_wide_from_str(arena, str_builder_result(&command_line));
}

/* The environment block CreateProcessW expects: "NAME=value\0" entries, then one more '\0'. */
static wchar_t *build_environment(Arena *arena, const ProcessCommand *command) {
    if (command->environment == nullptr) {
        return nullptr;
    }
    StrBuilder block;
    str_builder_init(&block, arena);
    for (size_t i = 0; i < command->environment_count; i++) {
        str_builder_append(&block, command->environment[i]);
        str_builder_append_char(&block, '\0');
    }
    str_builder_append_char(&block, '\0');

    /* The '\0' separators survive because win32_wide_from_str converts by length, not up
       to the first '\0'. */
    return win32_wide_from_str(arena, str_builder_result(&block));
}

/* Starts the child with the three given handles as its standard streams. The handles must
   be inheritable; the caller closes its copies of the child's ends afterwards.
   Only those three are inherited (a handle list): without it the child would also inherit
   every other inheritable handle of asmdbg, such as the server's own standard output, and
   keep the UI's pipe open after the server exits. */
static bool spawn_with(const ProcessCommand *command, HANDLE standard_input,
                       HANDLE standard_output, HANDLE standard_error, DWORD flags,
                       PROCESS_INFORMATION *started, Error *error) {
    Arena scratch;
    arena_init(&scratch, 16 * 1024);

    HANDLE inherited[3];
    DWORD inherited_count = 0;
    HANDLE streams[] = { standard_input, standard_output, standard_error };
    for (size_t i = 0; i < 3; i++) {
        bool is_listed = false;
        for (DWORD j = 0; j < inherited_count; j++) {
            is_listed = is_listed || inherited[j] == streams[i];
        }
        if (!is_listed) {
            inherited[inherited_count++] = streams[i];
        }
    }
    SIZE_T list_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &list_size);
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = arena_alloc(&scratch, list_size);
    bool has_list = InitializeProcThreadAttributeList(attributes, 1, 0, &list_size)
                    && UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                 inherited, inherited_count * sizeof(HANDLE),
                                                 nullptr, nullptr);
    STARTUPINFOEXW startup = {
        .StartupInfo = {
            .cb = sizeof startup,
            .dwFlags = STARTF_USESTDHANDLES,
            .hStdInput = standard_input,
            .hStdOutput = standard_output,
            .hStdError = standard_error,
        },
        .lpAttributeList = has_list ? attributes : nullptr,
    };
    wchar_t *working_directory = command->working_directory.length > 0
                                     ? win32_wide_from_str(&scratch, command->working_directory)
                                     : nullptr;
    DWORD extended = has_list ? EXTENDED_STARTUPINFO_PRESENT : 0;
    bool created = CreateProcessW(nullptr, build_command_line(&scratch, command), nullptr,
                                  nullptr, TRUE, flags | CREATE_UNICODE_ENVIRONMENT | extended,
                                  build_environment(&scratch, command), working_directory,
                                  &startup.StartupInfo, started);
    if (!created) {
        win32_error_from_last(error, "starting %.*s", STR_PRINT(command->program));
    }
    if (has_list) {
        DeleteProcThreadAttributeList(attributes);
    }
    arena_free(&scratch);
    if (!created) {
        return false;
    }

    CloseHandle(started->hThread);
    return true;
}

static bool spawn(const ProcessCommand *command, HANDLE standard_input, HANDLE standard_output,
                  HANDLE standard_error, PROCESS_INFORMATION *started, Error *error) {
    DWORD flags = command->new_console ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW;
    return spawn_with(command, standard_input, standard_output, standard_error, flags, started,
                      error);
}

/* A pipe whose child end can be inherited and whose end kept by asmdbg cannot, so the
   child does not hold our end open and we see end-of-file when it exits. */
static bool create_pipe(HANDLE *parent_end, HANDLE *child_end, bool child_reads, Error *error) {
    SECURITY_ATTRIBUTES inheritable = { .nLength = sizeof inheritable, .bInheritHandle = TRUE };
    HANDLE read_end;
    HANDLE write_end;
    if (!CreatePipe(&read_end, &write_end, &inheritable, 0)) {
        win32_error_from_last(error, "creating a pipe");
        return false;
    }
    *parent_end = child_reads ? write_end : read_end;
    *child_end = child_reads ? read_end : write_end;
    SetHandleInformation(*parent_end, HANDLE_FLAG_INHERIT, 0);
    return true;
}

static HANDLE open_null_device(void) {
    SECURITY_ATTRIBUTES inheritable = { .nLength = sizeof inheritable, .bInheritHandle = TRUE };
    return CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                       OPEN_EXISTING, 0, nullptr);
}

/* Moves whatever is waiting in the pipe into the builder. Returns false once the pipe is
   closed on the other side and empty. */
static bool drain_pipe(HANDLE pipe, StrBuilder *collected, bool *read_something) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
        return false;  /* ERROR_BROKEN_PIPE: the child closed its end */
    }
    while (available > 0) {
        char buffer[4096];
        DWORD wanted = available < sizeof buffer ? available : sizeof buffer;
        DWORD bytes_read = 0;
        if (!ReadFile(pipe, buffer, wanted, &bytes_read, nullptr) || bytes_read == 0) {
            return false;
        }
        str_builder_append(collected, (Str){ buffer, bytes_read });
        available -= bytes_read;
        *read_something = true;
    }
    return true;
}

static void close_handles(HANDLE *handles, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (handles[i] != nullptr && handles[i] != INVALID_HANDLE_VALUE) {
            CloseHandle(handles[i]);
        }
    }
}

/* With timeout 0 there is no deadline: waiting is unlimited. */
static DWORD milliseconds_until(ULONGLONG deadline, uint32_t timeout_ms) {
    if (timeout_ms == 0) {
        return INFINITE;
    }
    ULONGLONG now = GetTickCount64();
    return now < deadline ? (DWORD)(deadline - now) : 0;
}

/* Collects both streams until the child closes them, then waits for it to exit. Returns
   false if the deadline passes first. */
static bool collect_until_exit(HANDLE process, HANDLE stdout_read, HANDLE stderr_read,
                               StrBuilder *collected_output, StrBuilder *collected_error,
                               uint32_t timeout_ms) {
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    bool output_open = true;
    bool error_open = true;
    while (output_open || error_open) {
        bool read_something = false;
        if (output_open) {
            output_open = drain_pipe(stdout_read, collected_output, &read_something);
        }
        if (error_open) {
            error_open = drain_pipe(stderr_read, collected_error, &read_something);
        }
        if (milliseconds_until(deadline, timeout_ms) == 0) {
            return false;
        }
        if (!read_something) {
            Sleep(1);
        }
    }
    return WaitForSingleObject(process, milliseconds_until(deadline, timeout_ms)) == WAIT_OBJECT_0;
}

bool process_find_program(Arena *arena, Str name, Str *path) {
    if (name.length == 0) {
        return false;
    }
    if (file_exists(name)) {
        *path = file_full_path(arena, name);
        return true;
    }
    wchar_t *wide = win32_wide_from_str(arena, name);
    wchar_t found[MAX_PATH];
    DWORD length = SearchPathW(nullptr, wide, L".exe", MAX_PATH, found, nullptr);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    *path = win32_str_from_wide(arena, found);
    return true;
}

Str process_own_path(Arena *arena) {
    wchar_t path[32768];
    DWORD length = GetModuleFileNameW(nullptr, path, sizeof path / sizeof path[0]);
    path[length < sizeof path / sizeof path[0] ? length : 0] = L'\0';
    return win32_str_from_wide(arena, path);
}

Str process_own_folder(Arena *arena) {
    Str full = process_own_path(arena);
    size_t end = full.length;
    while (end > 0 && full.data[end - 1] != '\\' && full.data[end - 1] != '/') {
        end -= 1;
    }
    return str_slice(full, 0, end > 0 ? end - 1 : 0);
}

bool process_environment_variable(Arena *arena, Str name, Str *value) {
    wchar_t *wide = win32_wide_from_str(arena, name);
    DWORD needed = GetEnvironmentVariableW(wide, nullptr, 0);
    if (needed == 0) {
        return false;
    }
    wchar_t *buffer = arena_alloc(arena, needed * sizeof(wchar_t));
    if (GetEnvironmentVariableW(wide, buffer, needed) + 1 != needed) {
        return false;
    }
    *value = win32_str_from_wide(arena, buffer);
    return true;
}

void process_set_environment_variable(Str name, Str value) {
    Arena scratch;
    arena_init(&scratch, 4096);
    SetEnvironmentVariableW(win32_wide_from_str(&scratch, name), win32_wide_from_str(&scratch, value));
    arena_free(&scratch);
}

bool process_terminate_id(uint32_t process_id) {
    HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, process_id);
    if (process == nullptr) {
        return false;
    }
    bool ended = TerminateProcess(process, 1) != 0;
    CloseHandle(process);
    return ended;
}

bool process_run(Arena *arena, const ProcessCommand *command, ProcessOutput *output,
                 Error *error) {
    HANDLE stdout_read = nullptr;
    HANDLE stdout_write = nullptr;
    HANDLE stderr_read = nullptr;
    HANDLE stderr_write = nullptr;
    HANDLE null_input = open_null_device();
    PROCESS_INFORMATION started = {};

    bool ok = create_pipe(&stdout_read, &stdout_write, false, error) &&
              create_pipe(&stderr_read, &stderr_write, false, error) &&
              spawn(command, null_input, stdout_write, stderr_write, &started, error);

    /* The child has its own copies now; ours would keep the pipes from ever closing. */
    HANDLE child_ends[] = { null_input, stdout_write, stderr_write };
    close_handles(child_ends, 3);
    if (!ok) {
        HANDLE parent_ends[] = { stdout_read, stderr_read };
        close_handles(parent_ends, 2);
        return false;
    }

    StrBuilder collected_output;
    StrBuilder collected_error;
    str_builder_init(&collected_output, arena);
    str_builder_init(&collected_error, arena);
    bool finished = collect_until_exit(started.hProcess, stdout_read, stderr_read,
                                       &collected_output, &collected_error, command->timeout_ms);
    DWORD exit_code = 0;
    if (finished) {
        GetExitCodeProcess(started.hProcess, &exit_code);
    } else {
        TerminateProcess(started.hProcess, 1);
        error_set(error, "%.*s did not finish within %u ms", STR_PRINT(command->program),
                  command->timeout_ms);
    }
    HANDLE remaining_handles[] = { stdout_read, stderr_read, started.hProcess };
    close_handles(remaining_handles, 3);
    if (!finished) {
        return false;
    }

    *output = (ProcessOutput){
        .standard_output = str_builder_result(&collected_output),
        .standard_error = str_builder_result(&collected_error),
        .exit_code = (int)exit_code,
    };
    return true;
}

bool process_start(const ProcessCommand *command, Process *process, Error *error) {
    HANDLE input_write = nullptr;
    HANDLE input_read = nullptr;
    HANDLE output_read = nullptr;
    HANDLE output_write = nullptr;
    PROCESS_INFORMATION started = {};

    bool ok = create_pipe(&input_write, &input_read, true, error) &&
              create_pipe(&output_read, &output_write, false, error) &&
              spawn(command, input_read, output_write, output_write, &started, error);

    HANDLE child_ends[] = { input_read, output_write };
    close_handles(child_ends, 2);
    if (!ok) {
        HANDLE parent_ends[] = { input_write, output_read };
        close_handles(parent_ends, 2);
        return false;
    }

    *process = (Process){ .process = started.hProcess, .input = input_write, .output = output_read };
    return true;
}

bool process_start_detached(const ProcessCommand *command, Error *error) {
    HANDLE null_device = open_null_device();
    PROCESS_INFORMATION started = {};
    bool ok = spawn_with(command, null_device, null_device, null_device,
                         CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, &started, error);
    CloseHandle(null_device);
    if (ok) {
        CloseHandle(started.hProcess);
    }
    return ok;
}

bool process_start_unattached(const ProcessCommand *command, Process *process, Error *error) {
    HANDLE null_device = open_null_device();
    PROCESS_INFORMATION started = {};
    DWORD flags = command->new_console ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW;
    bool ok = spawn_with(command, null_device, null_device, null_device, flags, &started, error);
    CloseHandle(null_device);
    if (!ok) {
        return false;
    }
    *process = (Process){ .process = started.hProcess };
    return true;
}

bool process_write(Process *process, Str text, Error *error) {
    size_t written = 0;
    while (written < text.length) {
        DWORD chunk = 0;
        if (!WriteFile(process->input, text.data + written, (DWORD)(text.length - written),
                       &chunk, nullptr)) {
            win32_error_from_last(error, "writing to the program");
            return false;
        }
        written += chunk;
    }
    return true;
}

bool process_read(Process *process, char *buffer, size_t capacity, size_t *bytes_read,
                  Error *error) {
    DWORD count = 0;
    if (!ReadFile(process->output, buffer, (DWORD)capacity, &count, nullptr)) {
        if (GetLastError() == ERROR_BROKEN_PIPE) {
            *bytes_read = 0;
            return true;
        }
        win32_error_from_last(error, "reading from the program");
        return false;
    }
    *bytes_read = count;
    return true;
}

static HANDLE open_console_device(const wchar_t *name) {
    SECURITY_ATTRIBUTES inheritable = { .nLength = sizeof inheritable, .bInheritHandle = TRUE };
    return CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       &inheritable, OPEN_EXISTING, 0, nullptr);
}

bool process_start_in_console(const ProcessCommand *command, Process *process, Error *error) {
    HANDLE input = open_console_device(L"CONIN$");
    HANDLE output = open_console_device(L"CONOUT$");
    PROCESS_INFORMATION started = {};
    bool ok = input != INVALID_HANDLE_VALUE && output != INVALID_HANDLE_VALUE;
    if (!ok) {
        win32_error_from_last(error, "opening the console");
    }
    ok = ok && spawn_with(command, input, output, output, 0, &started, error);
    HANDLE ends[] = { input, output };
    close_handles(ends, 2);
    *process = (Process){ .process = ok ? started.hProcess : nullptr };
    return ok;
}

bool process_watch_id(uint32_t process_id, Process *process) {
    HANDLE handle = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    *process = (Process){ .process = handle };
    return handle != nullptr;
}

uint32_t process_id(const Process *process) {
    return GetProcessId(process->process);
}

bool process_has_exited(Process *process, int *exit_code) {
    DWORD code = 0;
    if (WaitForSingleObject(process->process, 0) != WAIT_OBJECT_0
        || !GetExitCodeProcess(process->process, &code)) {
        return false;
    }
    *exit_code = (int)code;
    return true;
}

bool process_wait(Process *process, int *exit_code, Error *error) {
    DWORD code = 0;
    if (WaitForSingleObject(process->process, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process->process, &code)) {
        win32_error_from_last(error, "waiting for the program");
        return false;
    }
    *exit_code = (int)code;
    return true;
}

void process_kill(Process *process) {
    TerminateProcess(process->process, 1);
}

void process_close(Process *process) {
    HANDLE handles[] = { process->input, process->output, process->process };
    close_handles(handles, 3);
    *process = (Process){};
}
