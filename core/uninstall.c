/*
 * uninstall.c — the uninstaller the installer puts next to the UI as uninstall.exe.
 *
 *     uninstall.exe [/S]
 *
 * Removes everything asmdbg installed for this user: the program's folder (the one this
 * executable is in), the tools, documentation and settings it downloaded or wrote
 * (%LOCALAPPDATA%\asmdbg), the Start menu shortcut, the entry in the Apps list and the files
 * the .NET installer unpacks into %TEMP%\.net. The user's projects are never touched. Without
 * /S it asks first and tells how it went; with /S it only reports problems on standard error.
 * The exit code is 0 when everything went, 1 when something is left (named in the message)
 * and 2 when it refused to start (not inside an installation, or asmdbg still running).
 *
 * A running program cannot delete its own file, so the last step hands the folder to a small
 * batch file in %TEMP% that waits for this process to end, removes the folder and deletes
 * itself. The folders come from the environment (LOCALAPPDATA, APPDATA, TEMP), which also
 * lets the tests point them at a scratch folder.
 */
#include <stdio.h>
#include <string.h>

#include "base/arena.h"
#include "base/dialog.h"
#include "base/file.h"
#include "base/process.h"
#include "base/registry.h"
#include "base/str.h"

static const char TITLE[] = "Desinstalar o asmdbg";
static const char UNINSTALL_KEY[] =
    "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\asmdbg";

typedef struct {
    Str install;                /* the folder of uninstall.exe */
    Str data;                   /* %LOCALAPPDATA%\asmdbg */
    Str shortcut;               /* the .lnk in the Start menu */
    Str installer_files;        /* %TEMP%\.net\AsmdbgSetup */
    Str temp;
    bool is_silent;
} Uninstall;

static Str environment_folder(Arena *arena, const char *name) {
    Str value;
    return process_environment_variable(arena, str_from_cstr(name), &value) ? value : (Str){ 0 };
}

static Uninstall locate(Arena *arena, int argc, char **argv) {
    Uninstall uninstall = { .install = process_own_folder(arena) };
    for (int i = 1; i < argc; i++) {
        uninstall.is_silent = uninstall.is_silent || strcmp(argv[i], "/S") == 0
                              || strcmp(argv[i], "/s") == 0;
    }
    Str local = environment_folder(arena, "LOCALAPPDATA");
    Str roaming = environment_folder(arena, "APPDATA");
    uninstall.temp = environment_folder(arena, "TEMP");
    if (local.length > 0) {
        uninstall.data = file_join(arena, local, STR_LIT("asmdbg"));
    }
    if (roaming.length > 0) {
        uninstall.shortcut = file_join(
            arena, roaming, STR_LIT("Microsoft\\Windows\\Start Menu\\Programs\\asmdbg.lnk"));
    }
    if (uninstall.temp.length > 0) {
        uninstall.installer_files = file_join(arena, uninstall.temp, STR_LIT(".net\\AsmdbgSetup"));
    }
    return uninstall;
}

static void tell(const Uninstall *uninstall, Str text, bool is_problem) {
    if (uninstall->is_silent) {
        if (is_problem) {
            fprintf(stderr, "%.*s\n", STR_PRINT(text));
        }
        return;
    }
    dialog_tell(STR_LIT(TITLE), text, is_problem);
}

static bool is_installation(Arena *arena, Str folder) {
    return file_exists(file_join(arena, folder, STR_LIT("AsmdbgUI.exe")))
           && file_exists(file_join(arena, folder, STR_LIT("asmdbg.exe")));
}

static bool is_running(Arena *arena, Str folder) {
    return file_is_in_use(file_join(arena, folder, STR_LIT("AsmdbgUI.exe")))
           || file_is_in_use(file_join(arena, folder, STR_LIT("asmdbg.exe")));
}

static bool confirm(Arena *arena, const Uninstall *uninstall) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_format(&text, "Remover o asmdbg deste usuário?\n\nSerá apagado:\n"
                                     "• o programa: %.*s\n", STR_PRINT(uninstall->install));
    if (file_is_folder(uninstall->data)) {
        str_builder_append_format(&text, "• as ferramentas baixadas, a documentação e as "
                                         "configurações: %.*s\n", STR_PRINT(uninstall->data));
    }
    str_builder_append(&text, STR_LIT("• o atalho do Menu Iniciar e a entrada em Aplicativos\n\n"
                                      "Os seus projetos não são tocados."));
    return dialog_ask(STR_LIT(TITLE), str_builder_result(&text));
}

/* The entry in the Apps list goes only when it names this installation. */
static void remove_registration(Arena *arena, const Uninstall *uninstall, StrBuilder *problems) {
    Str location;
    Error error;
    bool is_ours = registry_user_string(arena, STR_LIT(UNINSTALL_KEY), STR_LIT("InstallLocation"),
                                        &location)
                   && file_same_path(file_full_path(arena, location), uninstall->install);
    if (is_ours && !registry_user_delete_key(STR_LIT(UNINSTALL_KEY), &error)) {
        str_builder_append_format(problems, "%s\n", error.message);
    }
}

static void remove_folder(Str folder, StrBuilder *problems) {
    Error error;
    if (folder.length > 0 && !file_remove_tree(folder, &error)) {
        str_builder_append_format(problems, "%s\n", error.message);
    }
}

/* Everything in the program's folder but this executable. */
static void empty_install_folder(Arena *arena, const Uninstall *uninstall, StrBuilder *problems) {
    Str self = process_own_path(arena);
    Vec entries = file_list_folder(arena, uninstall->install);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        Str path = file_join(arena, uninstall->install, entry->name);
        FileProblem problem;
        if (entry->is_folder) {
            remove_folder(path, problems);
        } else if (!file_same_path(path, self) && !file_delete(path, &problem)) {
            str_builder_append_format(problems, "nao consegui apagar %.*s\n", STR_PRINT(path));
        }
    }
}

/* The batch that removes the folder once this process is gone, and then itself. Paths go
   in as they are, with % doubled for cmd; the batch is UTF-8 (chcp 65001). */
static void hand_over_folder(Arena *arena, const Uninstall *uninstall, StrBuilder *problems) {
    StrBuilder folder;
    str_builder_init(&folder, arena);
    for (size_t i = 0; i < uninstall->install.length; i++) {
        char c = uninstall->install.data[i];
        Str piece = c == '%' ? STR_LIT("%%") : str_slice(uninstall->install, i, i + 1);
        str_builder_append(&folder, piece);
    }
    Str dir = str_builder_result(&folder);
    Str script = str_format(arena,
                            "@echo off\r\n"
                            "chcp 65001 >nul\r\n"
                            "for /l %%%%i in (1,1,60) do (\r\n"
                            "  if not exist \"%.*s\\\" goto done\r\n"
                            "  rmdir /s /q \"%.*s\" 2>nul\r\n"
                            "  if exist \"%.*s\\\" ping -n 2 127.0.0.1 >nul\r\n"
                            ")\r\n"
                            ":done\r\n"
                            "(goto) 2>nul & del \"%%~f0\"\r\n",
                            STR_PRINT(dir), STR_PRINT(dir), STR_PRINT(dir));
    Str batch = file_join(arena, uninstall->temp, STR_LIT("asmdbg-uninstall.cmd"));
    Str shell = environment_folder(arena, "ComSpec");
    Str arguments[] = { STR_LIT("/c"), batch };
    ProcessCommand command = {
        .program = shell.length > 0 ? shell : STR_LIT("cmd.exe"),
        .arguments = arguments,
        .argument_count = 2,
        .working_directory = uninstall->temp,
    };
    Error error;
    if (!file_write_all(batch, script, &error) || !process_start_detached(&command, &error)) {
        str_builder_append_format(problems, "%s\n", error.message);
    }
}

static int run(Arena *arena, const Uninstall *uninstall) {
    if (!is_installation(arena, uninstall->install)) {
        tell(uninstall, str_format(arena, "%.*s nao e uma instalacao do asmdbg: nada foi apagado.",
                                   STR_PRINT(uninstall->install)), true);
        return 2;
    }
    if (!uninstall->is_silent && !confirm(arena, uninstall)) {
        return 2;
    }
    if (is_running(arena, uninstall->install)) {
        tell(uninstall, STR_LIT("O asmdbg está aberto: feche-o e rode o desinstalador de novo."),
             true);
        return 2;
    }
    StrBuilder problems;
    str_builder_init(&problems, arena);
    FileProblem ignored;
    if (uninstall->shortcut.length > 0 && file_exists(uninstall->shortcut)) {
        (void)file_delete(uninstall->shortcut, &ignored);
    }
    remove_registration(arena, uninstall, &problems);
    remove_folder(uninstall->data, &problems);
    remove_folder(uninstall->installer_files, &problems);
    empty_install_folder(arena, uninstall, &problems);
    Str left = str_builder_result(&problems);
    if (left.length > 0) {
        tell(uninstall, str_format(arena, "O asmdbg foi removido, menos isto (feche o que estiver "
                                          "usando esses arquivos e apague-os):\n\n%.*s",
                                   STR_PRINT(left)), true);
    } else {
        tell(uninstall, STR_LIT("O asmdbg foi removido."), false);
    }
    hand_over_folder(arena, uninstall, &problems);
    return left.length > 0 ? 1 : 0;
}

int main(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Uninstall uninstall = locate(&arena, argc, argv);
    int status = run(&arena, &uninstall);
    arena_free(&arena);
    return status;
}
