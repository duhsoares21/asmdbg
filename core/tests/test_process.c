/*
 * tests/test_process.c — starting process_child and checking what it saw and printed.
 *
 * PROCESS_CHILD is the path of process_child.exe, set by tests/CMakeLists.txt.
 */
#include "base/process.h"
#include "tests/check.h"

static Arena arena;

/* Runs process_child with the given arguments and returns its standard output. */
static Str run_child(const Str *arguments, size_t argument_count) {
    ProcessCommand command = {
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = arguments,
        .argument_count = argument_count,
    };
    ProcessOutput output;
    Error error;
    if (!process_run(&arena, &command, &output, &error)) {
        return str_format(&arena, "error: %s", error.message);
    }
    return output.standard_output;
}

static void test_arguments_arrive_intact(void) {
    Str arguments[] = {
        STR_LIT("args"),
        STR_LIT("plain"),
        STR_LIT("with space"),
        STR_LIT(""),
        STR_LIT("quote\"inside"),
        STR_LIT("C:\\path with space\\"),
        STR_LIT("back\\\\slashes\\\"quote"),
        STR_LIT("acentua\xC3\xA7\xC3\xA3o"),
        STR_LIT("tab\there"),
    };
    CHECK_STR(run_child(arguments, 9),
              STR_LIT("plain\nwith space\n\nquote\"inside\nC:\\path with space\\\n"
                      "back\\\\slashes\\\"quote\nacentua\xC3\xA7\xC3\xA3o\ntab\there\n"));
}

static void test_working_directory_and_environment(void) {
    Str cwd_arguments[] = { STR_LIT("cwd") };
    ProcessCommand command = {
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = cwd_arguments,
        .argument_count = 1,
        .working_directory = STR_LIT("C:\\Windows"),
    };
    ProcessOutput output;
    Error error;
    CHECK(process_run(&arena, &command, &output, &error));
    CHECK_STR(output.standard_output, STR_LIT("C:\\Windows\n"));

    Str env_arguments[] = { STR_LIT("env"), STR_LIT("ASMDBG_TEST") };
    Str environment[] = { STR_LIT("ASMDBG_TEST=valor \xC3\xA9"), STR_LIT("OTHER=1") };
    command = (ProcessCommand){
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = env_arguments,
        .argument_count = 2,
        .environment = environment,
        .environment_count = 2,
    };
    CHECK(process_run(&arena, &command, &output, &error));
    CHECK_STR(output.standard_output, STR_LIT("valor \xC3\xA9\n"));

    CHECK_STR(run_child(env_arguments, 2), STR_LIT("<unset>\n"));
}

static void test_exit_code_and_streams(void) {
    Str exit_arguments[] = { STR_LIT("exit"), STR_LIT("7") };
    ProcessCommand command = {
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = exit_arguments,
        .argument_count = 2,
    };
    ProcessOutput output;
    Error error;
    CHECK(process_run(&arena, &command, &output, &error));
    CHECK(output.exit_code == 7);

    Str stderr_arguments[] = { STR_LIT("stderr") };
    command.arguments = stderr_arguments;
    command.argument_count = 1;
    CHECK(process_run(&arena, &command, &output, &error));
    CHECK(output.exit_code == 0);
    CHECK_STR(output.standard_output, STR_LIT("to stdout"));
    CHECK_STR(output.standard_error, STR_LIT("to stderr"));
}

/* Both streams far beyond a pipe's buffer: reading only one of them would hang here. */
static void test_large_output_on_both_streams(void) {
    Str arguments[] = { STR_LIT("both"), STR_LIT("1048576") };
    ProcessCommand command = {
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = arguments,
        .argument_count = 2,
        .timeout_ms = 20000,
    };
    ProcessOutput output;
    Error error;
    CHECK(process_run(&arena, &command, &output, &error));
    CHECK(output.standard_output.length == 1048576);
    CHECK(output.standard_error.length == 1048576);
}

static void test_timeout_and_missing_program(void) {
    Str arguments[] = { STR_LIT("sleep"), STR_LIT("5000") };
    ProcessCommand command = {
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = arguments,
        .argument_count = 2,
        .timeout_ms = 200,
    };
    ProcessOutput output;
    Error error;
    CHECK(!process_run(&arena, &command, &output, &error));
    CHECK(str_ends_with(str_from_cstr(error.message), STR_LIT("did not finish within 200 ms")));

    command = (ProcessCommand){ .program = STR_LIT("C:\\no\\such\\program.exe") };
    CHECK(!process_run(&arena, &command, &output, &error));
    CHECK(str_starts_with(str_from_cstr(error.message),
                          STR_LIT("starting C:\\no\\such\\program.exe: ")));
}

/* The long-running mode, as gdb is used: write a line, read the echo, close, wait. */
static void test_conversation_with_a_running_program(void) {
    Str arguments[] = { STR_LIT("cat") };
    ProcessCommand command = {
        .program = STR_LIT(PROCESS_CHILD),
        .arguments = arguments,
        .argument_count = 1,
    };
    Process process;
    Error error;
    CHECK(process_start(&command, &process, &error));
    CHECK(process_write(&process, STR_LIT("-exec-run\n"), &error));

    char buffer[64];
    size_t total = 0;
    while (total < 10) {
        size_t bytes_read = 0;
        CHECK(process_read(&process, buffer + total, sizeof buffer - total, &bytes_read, &error));
        if (bytes_read == 0) {
            break;
        }
        total += bytes_read;
    }
    CHECK_STR(((Str){ buffer, total }), STR_LIT("-exec-run\n"));

    process_kill(&process);
    int exit_code = 0;
    CHECK(process_wait(&process, &exit_code, &error));
    CHECK(exit_code == 1);
    size_t bytes_read = 99;
    CHECK(process_read(&process, buffer, sizeof buffer, &bytes_read, &error));
    CHECK(bytes_read == 0);
    process_close(&process);
}

static void test_find_program(void) {
    Str path;
    CHECK(process_find_program(&arena, STR_LIT("cmd"), &path));
    CHECK(str_ends_with(path, STR_LIT("cmd.exe")) || str_ends_with(path, STR_LIT("CMD.EXE")));
    Str again;
    CHECK(process_find_program(&arena, path, &again));      /* a full path: the file itself */
    CHECK(!process_find_program(&arena, STR_LIT("asmdbg-no-such-program"), &path));
    CHECK(!process_find_program(&arena, STR_LIT(""), &path));
}

int main(void) {
    arena_init(&arena, 64 * 1024);
    test_arguments_arrive_intact();
    test_working_directory_and_environment();
    test_exit_code_and_streams();
    test_large_output_on_both_streams();
    test_timeout_and_missing_program();
    test_conversation_with_a_running_program();
    test_find_program();
    arena_free(&arena);
    return check_exit_code();
}
