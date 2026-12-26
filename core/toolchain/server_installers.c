/*
 * toolchain/server_installers.c — servers from npm, dotnet and go. See server_installers.h.
 */
#include "toolchain/server_installers.h"

#include <string.h>

#include "base/file.h"
#include "base/process.h"
#include "toolchain/language_servers.h"

typedef enum : uint8_t { MANAGER_NPM, MANAGER_DOTNET, MANAGER_GO } Manager;

struct ServerInstaller {
    const char *key;
    const char *package;        /* the name the package manager knows */
    const char *version;
    const char *program;        /* one of the programs it installs */
    const char *license;
    Manager manager;
    uint64_t size;              /* about what it downloads, dependencies included */
};

static const ServerInstaller SERVERS[] = {
    { "pyright", "pyright", "1.1.414", "pyright-langserver.cmd", "MIT", MANAGER_NPM, 5794340 },
    { "typescript", "typescript", "7.1.2", "tsc.cmd", "Apache-2.0", MANAGER_NPM, 31168437 },
    { "vscode-langservers", "vscode-langservers-extracted", "4.10.0",
      "vscode-html-language-server.cmd", "MIT", MANAGER_NPM, 37083032 },
    { "intelephense", "intelephense", "1.18.5", "intelephense.cmd",
      "própria do Intelephense, com recursos pagos", MANAGER_NPM, 72278365 },
    { "bash-language-server", "bash-language-server", "5.8.1", "bash-language-server.cmd",
      "MIT", MANAGER_NPM, 12750252 },
    { "yaml-language-server", "yaml-language-server", "2.0.0", "yaml-language-server.cmd",
      "MIT", MANAGER_NPM, 12762609 },
    { "docker-langserver", "dockerfile-language-server-nodejs", "0.15.0",
      "docker-langserver.cmd", "MIT", MANAGER_NPM, 2996618 },
    { "csharp-ls", "csharp-ls", "0.28.0", "csharp-ls.exe", "MIT", MANAGER_DOTNET, 21643814 },
    { "gopls", "golang.org/x/tools/gopls", "0.25.0", "gopls.exe", "BSD-3-Clause", MANAGER_GO,
      38269858 },
};
constexpr size_t SERVER_COUNT = sizeof SERVERS / sizeof SERVERS[0];

const ServerInstaller *server_installer_find(Str key) {
    for (size_t i = 0; i < SERVER_COUNT; i++) {
        if (str_equal(key, str_from_cstr(SERVERS[i].key))) {
            return &SERVERS[i];
        }
    }
    return nullptr;
}

bool server_installer_uses_node(const ServerInstaller *server) {
    return server->manager == MANAGER_NPM;
}

Str server_installer_title(Arena *arena, const ServerInstaller *server) {
    return str_format(arena, "%s %s", server->key, server->version);
}

/* ------------------------------------------------------------------ what is installed */

static const ToolchainPackage *node_package(void) {
    ToolchainInstall install = { .packages = LANGUAGE_SERVERS,
                                 .package_count = LANGUAGE_SERVER_COUNT };
    return toolchain_package_find(&install, STR_LIT("node"));
}

/* Where the server goes: npm's share the folder of node.exe. */
static Str server_folder(Arena *arena, const ServerInstaller *server, Str root) {
    if (server->manager == MANAGER_NPM) {
        return toolchain_package_folder(arena, node_package(), root);
    }
    return file_join(arena, root, str_format(arena, "%s-%s", server->key, server->version));
}

/* npm writes the package before the .cmd and replaces it in place in an update, so the
   version of the package counts too. */
static bool has_pinned_npm_package(Arena *arena, const ServerInstaller *server, Str folder) {
    Str path = file_join(arena, folder,
                         str_format(arena, "node_modules\\%s\\package.json", server->package));
    Str text;
    Value *package;
    Error ignored;
    if (!file_read_all(arena, path, &text, &ignored)
        || !json_parse(arena, text, &package, &ignored)) {
        return false;
    }
    const Value *version = value_object_get(package, STR_LIT("version"));
    return version != nullptr && version->kind == VALUE_STRING
           && str_equal(version->string, str_from_cstr(server->version));
}

bool server_installer_is_installed(Arena *arena, const ServerInstaller *server, Str root) {
    Str folder = server_folder(arena, server, root);
    if (!file_exists(file_join(arena, folder, str_from_cstr(server->program)))) {
        return false;
    }
    return server->manager != MANAGER_NPM
           || (toolchain_package_is_installed(arena, node_package(), root)
               && has_pinned_npm_package(arena, server, folder));
}

/* ------------------------------------------------------------------ the package managers */

static const char *const MANAGER_NAMES[] = {
    [MANAGER_NPM] = "npm", [MANAGER_DOTNET] = "dotnet", [MANAGER_GO] = "go",
};

/* The program of the SDK; false when it is not installed. */
static bool find_sdk(Arena *arena, const ServerInstaller *server, Str *program) {
    Str name = server->manager == MANAGER_DOTNET ? STR_LIT("dotnet") : STR_LIT("go");
    return process_find_program(arena, name, program);
}

static const char *sdk_name(const ServerInstaller *server) {
    return server->manager == MANAGER_DOTNET ? "SDK do .NET" : "Go";
}

static const char *sdk_page(const ServerInstaller *server) {
    return server->manager == MANAGER_DOTNET ? "https://dotnet.microsoft.com/download"
                                             : "https://go.dev/dl/";
}

static bool run_manager(Arena *arena, const ServerInstaller *server, Str program,
                        const Str *arguments, size_t count, Str *output, Error *error) {
    ProcessCommand command = { .program = program, .arguments = arguments,
                               .argument_count = count };
    ProcessOutput result;
    if (!process_run(arena, &command, &result, error)) {
        return false;
    }
    *output = str_format(arena, "%.*s%.*s", STR_PRINT(result.standard_output),
                         STR_PRINT(result.standard_error));
    if (result.exit_code != 0) {
        error_set(error, "a instalação de %s falhou (código %d)", server->package,
                  result.exit_code);
        return false;
    }
    return true;
}

static bool run_npm(Arena *arena, const ServerInstaller *server, Str root, Str folder,
                    Str *output, Error *error) {
    Str cache = file_join(arena, root, STR_LIT("npm-cache"));
    /* --ignore-scripts: none of these packages needs to run code to be installed */
    Str arguments[] = {
        file_join(arena, folder, STR_LIT("node_modules\\npm\\bin\\npm-cli.js")),
        STR_LIT("install"), STR_LIT("--global"), STR_LIT("--prefix"), folder,
        STR_LIT("--cache"), cache, STR_LIT("--ignore-scripts"), STR_LIT("--no-audit"),
        STR_LIT("--no-fund"), STR_LIT("--no-update-notifier"),
        str_format(arena, "%s@%s", server->package, server->version),
    };
    bool ok = run_manager(arena, server, file_join(arena, folder, STR_LIT("node.exe")),
                          arguments, sizeof arguments / sizeof arguments[0], output, error);
    Error ignored;
    (void)file_remove_tree(cache, &ignored);
    return ok;
}

static bool run_dotnet(Arena *arena, const ServerInstaller *server, Str program, Str folder,
                       Str *output, Error *error) {
    Str arguments[] = {
        STR_LIT("tool"), STR_LIT("install"), str_from_cstr(server->package),
        STR_LIT("--version"), str_from_cstr(server->version), STR_LIT("--tool-path"), folder,
        STR_LIT("--allow-roll-forward"),    /* made for .NET 10; a newer one also runs it */
    };
    return run_manager(arena, server, program, arguments, sizeof arguments / sizeof arguments[0],
                       output, error);
}

static bool run_go(Arena *arena, const ServerInstaller *server, Str program, Str folder,
                   Str *output, Error *error) {
    process_set_environment_variable(STR_LIT("GOBIN"), folder);
    Str arguments[] = {
        STR_LIT("install"), str_format(arena, "%s@v%s", server->package, server->version),
    };
    return run_manager(arena, server, program, arguments, sizeof arguments / sizeof arguments[0],
                       output, error);
}

bool server_installer_run(Arena *arena, const ServerInstaller *server, Str root, Str *output,
                          Error *error) {
    *output = STR_LIT("");
    Str folder = server_folder(arena, server, root);
    if (server->manager == MANAGER_NPM) {
        return run_npm(arena, server, root, folder, output, error);
    }
    Str program;
    if (!find_sdk(arena, server, &program)) {
        error_set(error, "%s precisa do %s: %s", server->key, sdk_name(server),
                  sdk_page(server));
        return false;
    }
    /* what an interrupted installation left */
    if (!file_remove_tree(folder, error) || !file_make_folders(folder, error)) {
        return false;
    }
    return server->manager == MANAGER_DOTNET
               ? run_dotnet(arena, server, program, folder, output, error)
               : run_go(arena, server, program, folder, output, error);
}

/* ------------------------------------------------------------------ status */

static void set_text(Arena *arena, Value *row, Str key, const char *text) {
    value_object_set(row, key, value_new_string(arena, str_from_cstr(text)));
}

void server_installers_status(Arena *arena, Str root, Value *rows) {
    const ToolchainPackage *node = node_package();
    bool has_node = toolchain_package_is_installed(arena, node, root);
    for (size_t i = 0; i < SERVER_COUNT; i++) {
        const ServerInstaller *server = &SERVERS[i];
        Value *row = value_new_object(arena);
        set_text(arena, row, STR_LIT("key"), server->key);
        set_text(arena, row, STR_LIT("title"), server->package);
        set_text(arena, row, STR_LIT("version"), server->version);
        set_text(arena, row, STR_LIT("license"), server->license);
        set_text(arena, row, STR_LIT("manager"), MANAGER_NAMES[server->manager]);
        bool adds_node = server->manager == MANAGER_NPM && !has_node;
        value_object_set(row, STR_LIT("size"),
                         value_new_unsigned(arena, server->size + (adds_node ? node->size : 0)));
        Value *path = value_new_null(arena);
        Str program;
        if (server_installer_is_installed(arena, server, root)) {
            Str folder = server_folder(arena, server, root);
            program = file_join(arena, folder, str_from_cstr(server->program));
            path = value_new_string(arena, file_full_path(arena, program));
        } else if (server->manager != MANAGER_NPM && !find_sdk(arena, server, &program)) {
            set_text(arena, row, STR_LIT("needs"), sdk_name(server));
            set_text(arena, row, STR_LIT("needs_url"), sdk_page(server));
        }
        value_object_set(row, STR_LIT("path"), path);
        value_array_push(rows, row);
    }
}
