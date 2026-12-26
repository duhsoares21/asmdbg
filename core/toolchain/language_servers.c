/*
 * toolchain/language_servers.c — the pinned language servers. See language_servers.h.
 */
#include "toolchain/language_servers.h"

#include "base/app_folder.h"
#include "base/file.h"
#include "base/process.h"
#include "toolchain/server_installers.h"

static const char *const HERE[] = { ".", nullptr };
static const char *const BIN[] = { "bin", nullptr };
static const char *const NONE[] = { nullptr };

static const ToolchainTool CLANGD_TOOLS[] = {
    { "clangd", "bin/clangd.exe" }, { nullptr, nullptr },
};
static const char *const CLANGD_LICENSES[] = { "LICENSE.TXT", nullptr };

static const ToolchainTool RUST_TOOLS[] = {
    { "rust-analyzer", "rust-analyzer.exe" }, { nullptr, nullptr },
};
static const char *const RUST_EXCLUDE[] = { "rust_analyzer.pdb", nullptr };

static const ToolchainTool LUA_TOOLS[] = {
    { "lua-language-server", "bin/lua-language-server.exe" }, { nullptr, nullptr },
};
static const char *const LUA_LICENSES[] = { "LICENSE", nullptr };

static const ToolchainTool TAPLO_TOOLS[] = { { "taplo", "taplo.exe" }, { nullptr, nullptr } };

static const ToolchainTool RUFF_TOOLS[] = { { "ruff", "ruff.exe" }, { nullptr, nullptr } };

static const ToolchainTool CMAKE_LSP_TOOLS[] = {
    { "neocmakelsp", "neocmakelsp.exe" }, { nullptr, nullptr },
};

static const ToolchainTool MARKSMAN_TOOLS[] = {
    { "marksman", "marksman.exe" }, { nullptr, nullptr },
};

static const ToolchainTool NODE_TOOLS[] = {
    { "node", "node.exe" }, { "npm", "node_modules/npm/bin/npm-cli.js" }, { nullptr, nullptr },
};
static const char *const NODE_EXCLUDE[] = { "node_modules/corepack/", nullptr };
static const char *const NODE_LICENSES[] = { "LICENSE", nullptr };

const ToolchainPackage LANGUAGE_SERVERS[] = {
    {
        .key = "clangd",
        .title = "clangd",
        .version = "23.1.0",
        .url = "https://github.com/clangd/clangd/releases/download/23.1.0/"
               "clangd-windows-23.1.0.zip",
        .sha256 = "23412a240756a162e7b98a282f36aa2a23a88db5ce16a0cbc4fef7253768c810",
        .size = 29690805,
        .strip = "clangd_23.1.0/",
        .tools = CLANGD_TOOLS,
        .bin_dirs = BIN,
        .license = "Apache-2.0 WITH LLVM-exception",
        .license_url = "https://llvm.org/LICENSE.txt",
        .source_url = "https://github.com/clangd/clangd/releases/tag/23.1.0",
        .components = NONE,
        .exclude = NONE,
        .license_files = CLANGD_LICENSES,
    },
    {
        .key = "rust-analyzer",
        .title = "rust-analyzer",
        .version = "2026-12-21",
        .url = "https://github.com/rust-lang/rust-analyzer/releases/download/2026-12-21/"
               "rust-analyzer-x86_64-pc-windows-msvc.zip",
        .sha256 = "7017954a289487bf62a7d72a95f122ad70278a24bbbb8914b30492bb73ab7138",
        .size = 18325094,
        .strip = "",
        .tools = RUST_TOOLS,
        .bin_dirs = HERE,
        .license = "MIT OR Apache-2.0",
        .license_url = "https://github.com/rust-lang/rust-analyzer/blob/2026-12-21/LICENSE-MIT",
        .source_url = "https://github.com/rust-lang/rust-analyzer/tree/2026-12-21",
        .components = NONE,
        .exclude = RUST_EXCLUDE,
        .license_files = NONE,
    },
    {
        .key = "lua-language-server",
        .title = "lua-language-server",
        .version = "3.19.4",
        .url = "https://github.com/LuaLS/lua-language-server/releases/download/3.19.4/"
               "lua-language-server-3.19.4-win32-x64.zip",
        .sha256 = "2e4c5e5bf7c0efc88af194c16e5defe2bda684ed9c26bdcdfeb8408ca889e95c",
        .size = 4504607,
        .strip = "",
        .tools = LUA_TOOLS,
        .bin_dirs = BIN,
        .license = "MIT",
        .license_url = "https://github.com/LuaLS/lua-language-server/blob/3.19.4/LICENSE",
        .source_url = "https://github.com/LuaLS/lua-language-server/tree/3.19.4",
        .components = NONE,
        .exclude = NONE,
        .license_files = LUA_LICENSES,
    },
    {
        .key = "taplo",
        .title = "taplo",
        .version = "0.10.0",
        .url = "https://github.com/tamasfe/taplo/releases/download/0.10.0/"
               "taplo-windows-x86_64.zip",
        .sha256 = "1615eed140039bd58e7089109883b1c434de5d6de8f64a993e6e8c80ca57bdf9",
        .size = 5182591,
        .strip = "",
        .tools = TAPLO_TOOLS,
        .bin_dirs = HERE,
        .license = "MIT",
        .license_url = "https://github.com/tamasfe/taplo/blob/0.10.0/LICENSE.md",
        .source_url = "https://github.com/tamasfe/taplo/tree/0.10.0",
        .components = NONE,
        .exclude = NONE,
        .license_files = NONE,
    },
    {
        .key = "ruff",
        .title = "ruff",
        .version = "0.17.8",
        .url = "https://github.com/astral-sh/ruff/releases/download/0.17.8/"
               "ruff-x86_64-pc-windows-msvc.zip",
        .sha256 = "ed862f3aa59beac013c20006dc283b2b8db9ffe2eae04d2fbe36e2ada9c2bed0",
        .size = 10436119,
        .strip = "",
        .tools = RUFF_TOOLS,
        .bin_dirs = HERE,
        .license = "MIT",
        .license_url = "https://github.com/astral-sh/ruff/blob/0.17.8/LICENSE",
        .source_url = "https://github.com/astral-sh/ruff/tree/0.17.8",
        .components = NONE,
        .exclude = NONE,
        .license_files = NONE,
    },
    {
        .key = "neocmakelsp",
        .title = "neocmakelsp",
        .version = "0.12.1",
        .url = "https://github.com/neocmakelsp/neocmakelsp/releases/download/v0.12.1/"
               "neocmakelsp-x86_64-pc-windows-msvc.zip",
        .sha256 = "dd4673f14bcbc781a987df18a8157b85ba6bc133b0f8d13f5b3dba4f94fdfd64",
        .size = 3847415,
        .strip = "",
        .tools = CMAKE_LSP_TOOLS,
        .bin_dirs = HERE,
        .license = "MIT",
        .license_url = "https://github.com/neocmakelsp/neocmakelsp/blob/v0.12.1/LICENSE",
        .source_url = "https://github.com/neocmakelsp/neocmakelsp/tree/v0.12.1",
        .components = NONE,
        .exclude = NONE,
        .license_files = NONE,
    },
    {
        .key = "marksman",
        .title = "marksman",
        .version = "2026-12-18",
        .url = "https://github.com/artempyanykh/marksman/releases/download/2026-12-18/"
               "marksman.exe",
        .sha256 = "549108489d30436c98e8a565707d8eea339375ad72b54109209b1d3e19398ae1",
        .size = 20844576,
        .strip = "",
        .tools = MARKSMAN_TOOLS,
        .bin_dirs = HERE,
        .license = "MIT",
        .license_url = "https://github.com/artempyanykh/marksman/blob/2026-12-18/LICENSE",
        .source_url = "https://github.com/artempyanykh/marksman/tree/2026-12-18",
        .components = NONE,
        .exclude = NONE,
        .license_files = NONE,
    },
    /* Not a server: what the ones written in JavaScript run on (toolchain/server_installers). */
    {
        .key = "node",
        .title = "Node.js",
        .version = "26.15.1",
        .url = "https://nodejs.org/dist/v26.15.1/node-v26.15.1-win-x64.zip",
        .sha256 = "d2547f11d5f9b9d227c73ae32ce7c47ea9acfdf1fe77421268909c5e0c37de1e",
        .size = 41382715,
        .strip = "node-v26.15.1-win-x64/",
        .tools = NODE_TOOLS,
        .bin_dirs = HERE,
        .license = "MIT",
        .license_url = "https://github.com/nodejs/node/blob/v26.15.1/LICENSE",
        .source_url = "https://github.com/nodejs/node/tree/v26.15.1",
        .components = NONE,
        .exclude = NODE_EXCLUDE,
        .license_files = NODE_LICENSES,
    },
};
const size_t LANGUAGE_SERVER_COUNT = sizeof LANGUAGE_SERVERS / sizeof LANGUAGE_SERVERS[0];

Str language_servers_folder(Arena *arena) {
    Str folder;
    if (process_environment_variable(arena, STR_LIT("ASMDBG_SERVERS_DIR"), &folder)
        && folder.length > 0) {
        return file_full_path(arena, folder);
    }
    return file_join(arena, app_folder(arena), STR_LIT("servers"));
}

static void set_text(Arena *arena, Value *row, Str key, const char *text) {
    value_object_set(row, key, value_new_string(arena, str_from_cstr(text)));
}

Value *language_servers_status(Arena *arena) {
    Str root = language_servers_folder(arena);
    Value *rows = value_new_array(arena);
    for (size_t i = 0; i < LANGUAGE_SERVER_COUNT; i++) {
        const ToolchainPackage *server = &LANGUAGE_SERVERS[i];
        Value *row = value_new_object(arena);
        set_text(arena, row, STR_LIT("key"), server->key);
        set_text(arena, row, STR_LIT("title"), server->title);
        set_text(arena, row, STR_LIT("version"), server->version);
        set_text(arena, row, STR_LIT("license"), server->license);
        value_object_set(row, STR_LIT("size"), value_new_unsigned(arena, server->size));
        Value *path = value_new_null(arena);
        if (toolchain_package_is_installed(arena, server, root)) {
            Str folder = toolchain_package_folder(arena, server, root);
            Str program = file_join(arena, folder, str_from_cstr(server->tools[0].path));
            path = value_new_string(arena, file_full_path(arena, program));
        }
        value_object_set(row, STR_LIT("path"), path);
        value_array_push(rows, row);
    }
    server_installers_status(arena, root, rows);
    return rows;
}
