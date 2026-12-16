/*
 * gdb/runner.c — the `run` command. See runner.h.
 *
 * gdb and the program get asmdbg's environment with the toolchain's folders first on PATH:
 * the DLLs of gdb and of the MinGW programs it runs, as the Python version does.
 */
#include "gdb/runner.h"

#include "analysis/project.h"
#include "base/file.h"
#include "gdb/aligncheck.h"
#include "gdb/explain.h"
#include "gdb/session.h"
#include "toolchain/toolset.h"

constexpr double RUN_TIMEOUT = 120.0;

static bool run_session(GdbSession *session, Arena *arena, bool check_alignment,
                        StrBuilder *output, GdbStop *stop, Error *error) {
    if (!check_alignment) {
        return gdb_session_run(session, arena, RUN_TIMEOUT, stop, error);
    }
    GdbAlignmentChecker checker;
    if (!gdb_align_init(&checker, session, arena, 3, error)
        || !gdb_align_run(&checker, arena, RUN_TIMEOUT, stop, error)) {
        return false;
    }
    str_builder_append(output, gdb_align_report(arena, &checker));
    return true;
}

int gdb_run(Arena *arena, const GdbRunOptions *options, Str *output, Str *problem) {
    StrBuilder out;
    str_builder_init(&out, arena);
    *output = (Str){ 0 };
    *problem = (Str){ 0 };
    Error error;
    Project project;
    bool has_project = false;
    Str config = options->config;
    if (config.length == 0 && file_exists(STR_LIT("asmdbg.toml"))) {
        config = STR_LIT("asmdbg.toml");
    }
    if (config.length > 0) {
        if (!project_load(arena, config, options->root, &project, &error)) {
            *problem = str_format(arena, "asmdbg: %s\n", error.message);
            return 2;
        }
        has_project = true;
    }
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    toolset_put_on_path(arena, &toolset);
    GdbSessionOptions session_options = {
        .program = options->program,
        .arguments = options->arguments,
        .gdb = options->gdb,
        .project = has_project ? &project : nullptr,
    };
    GdbSession session;
    if (!gdb_session_open(&session, &session_options, &error)) {
        *problem = str_format(arena, "asmdbg: %s\n", error.message);
        return 2;
    }
    GdbStop stop;
    int status = 0;
    if (!run_session(&session, arena, options->check_alignment, &out, &stop, &error)) {
        *problem = str_format(arena, "asmdbg: %s\n", error.message);
        status = 2;
    } else {
        str_builder_append(&out, gdb_session_output(&session, arena));
        GdbExplanation explanation;
        if (gdb_stop_crashed(&stop)) {
            if (gdb_explain(&session, arena, &stop, &explanation, &error)) {
                str_builder_append(&out, gdb_explanation_text(arena, &explanation));
            } else {
                *problem = str_format(arena, "asmdbg: %s\n", error.message);
            }
            status = GDB_RUN_CRASHED;
        } else if (gdb_stop_exited(&stop)) {
            str_builder_append_format(&out, "programa terminou com codigo %lld\n",
                                      (long long)(stop.has_exit_code ? stop.exit_code : 0));
        } else {
            str_builder_append_format(&out, "programa parou: %.*s\n", STR_PRINT(stop.reason));
        }
    }
    gdb_session_close(&session);
    *output = str_builder_result(&out);
    return status;
}
