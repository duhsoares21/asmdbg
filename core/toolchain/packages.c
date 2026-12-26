/*
 * toolchain/packages.c — the pinned packages, and downloading and extracting them. See
 * packages.h.
 */
#include "toolchain/packages.h"

#include <string.h>

#include "base/app_folder.h"
#include "base/clock.h"
#include "base/file.h"
#include "base/http.h"
#include "base/json.h"
#include "base/process.h"
#include "base/sha256.h"
#include "base/zip.h"

static const char MARKER[] = ".asmdbg-package.json";
static const char USER_AGENT[] = "asmdbg-toolchain";
constexpr double PROGRESS_INTERVAL = 0.25;      /* seconds between two progress reports */

static const ToolchainTool MINGW_TOOLS[] = {
    { "gcc", "bin/gcc.exe" }, { "gdb", "bin/gdb.exe" }, { nullptr, nullptr },
};
static const char *const BIN[] = { "bin", nullptr };
static const char *const HERE[] = { ".", nullptr };
static const char *const NONE[] = { nullptr };
static const char *const MINGW_COMPONENTS[] = {
    "GCC 16.2.0 - https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/",
    "GNU binutils 2.47 (snapshot 20260726) - https://sourceware.org/git/binutils-gdb.git",
    "GDB 18.1 - https://ftp.gnu.org/gnu/gdb/",
    "mingw-w64 14.0.0 - https://sourceforge.net/projects/mingw-w64/files/",
    "Build scripts and the full component list (with versions and sources): "
    "https://github.com/brechtsanders/winlibs_mingw",
    nullptr,
};
/* The tools asmdbg takes from their official packages (cmake, ninja, nasm), or does not use. */
static const char *const MINGW_EXCLUDE[] = {
    "bin/cmake.exe", "bin/cmake-gui.exe", "bin/ctest.exe", "bin/cpack.exe", "bin/cmcldeps.exe",
    "share/cmake-", "bin/ninja.exe", "bin/nasm.exe", "bin/ndisasm.exe", "bin/doxygen.exe",
    "bin/cppcheck.exe", "share/Cppcheck/", "bin/lto-dump.exe", "bin/premake5.exe",
    "bin/jwasm.exe", "bin/vsyasm.exe", "bin/yasm.exe", "bin/ytasm.exe", "share/info/",
    "share/man/", "share/doc/", nullptr,
};

static const ToolchainTool CMAKE_TOOLS[] = { { "cmake", "bin/cmake.exe" }, { nullptr, nullptr } };
static const char *const CMAKE_EXCLUDE[] = {
    "doc/cmake/html/", "doc/cmake/CMake.qch", "bin/cmake-gui.exe", "man/", nullptr,
};
static const char *const CMAKE_LICENSES[] = { "doc/cmake/LICENSE.rst", nullptr };

static const ToolchainTool NINJA_TOOLS[] = { { "ninja", "ninja.exe" }, { nullptr, nullptr } };
static const ToolchainTool NASM_TOOLS[] = { { "nasm", "nasm.exe" }, { nullptr, nullptr } };

const ToolchainPackage TOOLCHAIN_PACKAGES[] = {
    {
        .key = "mingw",
        .title = "MinGW-w64 GCC + binutils + GDB (WinLibs, UCRT)",
        .version = "16.2.0-r3",
        .url = "https://github.com/brechtsanders/winlibs_mingw/releases/download/"
               "16.2.0posix-23.1.3-14.0.0-ucrt-r3/"
               "winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip",
        .sha256 = "3c69305081e4a647144339a936244fcf7d3d9e558319e1ad7be2cd2886d4b6a1",
        .size = 276414382,
        .strip = "mingw64/",
        .tools = MINGW_TOOLS,
        .bin_dirs = BIN,
        .license = "GPL-3.0-or-later (GCC with the GCC Runtime Library Exception); mingw-w64: "
                   "ZPL 2.1 and public domain",
        .license_url = "https://www.gnu.org/licenses/gpl-3.0.html",
        .source_url = "https://github.com/brechtsanders/winlibs_mingw/releases/tag/"
                      "16.2.0posix-23.1.3-14.0.0-ucrt-r3",
        .components = MINGW_COMPONENTS,
        .exclude = MINGW_EXCLUDE,
        .license_files = NONE,
    },
    {
        .key = "cmake",
        .title = "CMake",
        .version = "4.5.1",
        .url = "https://github.com/Kitware/CMake/releases/download/v4.5.1/"
               "cmake-4.5.1-windows-x86_64.zip",
        .sha256 = "bfe6eadb245dc8213e0d3feea316b520cb2aae92f5667ffd76059ba6b05c430c",
        .size = 56581138,
        .strip = "cmake-4.5.1-windows-x86_64/",
        .tools = CMAKE_TOOLS,
        .bin_dirs = BIN,
        .license = "BSD-3-Clause",
        .license_url = "https://cmake.org/licensing/",
        .source_url = "https://github.com/Kitware/CMake/tree/v4.5.1",
        .components = NONE,
        .exclude = CMAKE_EXCLUDE,
        .license_files = CMAKE_LICENSES,
    },
    {
        .key = "ninja",
        .title = "Ninja",
        .version = "1.13.2",
        .url = "https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip",
        .sha256 = "07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65",
        .size = 291570,
        .strip = "",
        .tools = NINJA_TOOLS,
        .bin_dirs = HERE,
        .license = "Apache-2.0",
        .license_url = "https://github.com/ninja-build/ninja/blob/v1.13.2/COPYING",
        .source_url = "https://github.com/ninja-build/ninja/tree/v1.13.2",
        .components = NONE,
        .exclude = NONE,
        .license_files = NONE,
    },
    {
        .key = "nasm",
        .title = "NASM",
        .version = "3.02",
        .url = "https://www.nasm.us/pub/nasm/releasebuilds/3.02/win64/nasm-3.02-win64.zip",
        .sha256 = "161d0bfaff53c2f9e9f3e69fd0672323ebabafd1268976a5cec11be92a19aee7",
        .size = 641314,
        .strip = "nasm-3.02/",
        .tools = NASM_TOOLS,
        .bin_dirs = HERE,
        .license = "BSD-2-Clause",
        .license_url = "https://github.com/netwide-assembler/nasm/blob/nasm-3.02/LICENSE",
        .source_url = "https://www.nasm.us/pub/nasm/releasebuilds/3.02/",
        .components = NONE,
        .exclude = NONE,
        .license_files = NONE,
    },
};
const size_t TOOLCHAIN_PACKAGE_COUNT = sizeof TOOLCHAIN_PACKAGES / sizeof TOOLCHAIN_PACKAGES[0];

/* ------------------------------------------------------------------ paths */

/* `path` written as Python's pathlib writes a Windows path: backslashes, no final one. */
static Str windows_path(Arena *arena, Str path) {
    char *copy = arena_alloc(arena, path.length + 1);
    size_t length = 0;
    for (size_t i = 0; i < path.length; i++) {
        copy[length++] = path.data[i] == '/' ? '\\' : path.data[i];
    }
    while (length > 3 && copy[length - 1] == '\\') {
        length -= 1;
    }
    return (Str){ copy, length };
}

Str toolchain_folder(Arena *arena) {
    Str folder;
    if (process_environment_variable(arena, STR_LIT("ASMDBG_TOOLCHAIN_DIR"), &folder)
        && folder.length > 0) {
        return windows_path(arena, folder);
    }
    return file_join(arena, app_folder(arena), STR_LIT("toolchain"));
}

Str toolchain_package_folder(Arena *arena, const ToolchainPackage *package, Str root) {
    return file_join(arena, root, str_format(arena, "%s-%s", package->key, package->version));
}

/* `relative` ("bin/gcc.exe") inside `folder`. */
static Str inside(Arena *arena, Str folder, const char *relative) {
    return file_join(arena, folder, windows_path(arena, str_from_cstr(relative)));
}

bool toolchain_package_is_installed(Arena *arena, const ToolchainPackage *package, Str root) {
    Str folder = toolchain_package_folder(arena, package, root);
    Str text;
    Value *marker;
    Error ignored;
    if (!file_read_all(arena, file_join(arena, folder, str_from_cstr(MARKER)), &text, &ignored)
        || !json_parse(arena, text, &marker, &ignored) || marker->kind != VALUE_OBJECT) {
        return false;
    }
    const Value *sha256 = value_object_get(marker, STR_LIT("sha256"));
    if (sha256 == nullptr || sha256->kind != VALUE_STRING
        || !str_equal(sha256->string, str_from_cstr(package->sha256))) {
        return false;
    }
    for (const ToolchainTool *tool = package->tools; tool->tool != nullptr; tool++) {
        if (!file_exists(inside(arena, folder, tool->path))) {
            return false;
        }
    }
    return true;
}

const ToolchainPackage *toolchain_package_find(const ToolchainInstall *install, Str key) {
    for (size_t i = 0; i < install->package_count; i++) {
        if (str_equal(str_from_cstr(install->packages[i].key), key)) {
            return &install->packages[i];
        }
    }
    return nullptr;
}

/* Text for a file Python wrote with write_text: its '\n' became "\r\n". */
static Str windows_lines(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == '\n') {
            str_builder_append_char(&out, '\r');
        }
        str_builder_append_char(&out, text.data[i]);
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ progress */

typedef struct {
    const ToolchainInstall *install;
    const ToolchainPackage *package;
    ToolchainPhase phase;
    double last_report;
} Reporter;

static void report(Reporter *reporter, uint64_t done, uint64_t total, bool always) {
    const ToolchainInstall *install = reporter->install;
    if (install->progress == nullptr) {
        return;
    }
    double now = clock_seconds();
    if (always || now - reporter->last_report > PROGRESS_INTERVAL) {
        reporter->last_report = now;
        install->progress(install->context, reporter->package, reporter->phase, done, total);
    }
}

static void report_download(void *context, uint64_t done, uint64_t total) {
    Reporter *reporter = context;
    report(reporter, done, total > 0 ? total : reporter->package->size, false);
}

/* ------------------------------------------------------------------ download */

static Str archive_name(const ToolchainPackage *package) {
    Str url = str_from_cstr(package->url);
    size_t slash = url.length;
    while (slash > 0 && url.data[slash - 1] != '/') {
        slash -= 1;
    }
    return str_slice(url, slash, url.length);
}

/* Downloads the archive into `folder`, or keeps the one already there with the pinned
   SHA-256; its path goes to `archive`. */
static bool download(Arena *arena, Reporter *reporter, Str folder, Str *archive, Error *error) {
    const ToolchainPackage *package = reporter->package;
    if (!file_make_folders(folder, error)) {
        return false;
    }
    Str name = archive_name(package);
    Str target = file_join(arena, folder, name);
    Str sha256 = str_from_cstr(package->sha256);
    Str actual;
    Error ignored;
    *archive = target;
    if (file_exists(target) && sha256_file(arena, target, &actual, &ignored)
        && str_equal(actual, sha256)) {
        return true;
    }
    Str part = str_format(arena, "%.*s.part", STR_PRINT(target));
    reporter->phase = TOOLCHAIN_DOWNLOADING;
    reporter->last_report = -1.0;
    if (!http_download(arena, str_from_cstr(package->url), str_from_cstr(USER_AGENT), part,
                       &actual, report_download, reporter, error)) {
        error_prefix(error, "falha ao baixar %s", package->url);
        return false;
    }
    if (!str_equal(actual, sha256)) {
        FileProblem problem;
        (void)file_delete(part, &problem);
        error_set(error, "%.*s: SHA256 %.*s diferente do fixado %s", STR_PRINT(name),
                  STR_PRINT(actual), package->sha256);
        return false;
    }
    FileStamp stamp = { 0 };
    (void)file_stamp(part, &stamp);
    report(reporter, stamp.size, stamp.size, true);
    return file_replace(part, target, error);
}

/* ------------------------------------------------------------------ extraction */

static bool starts_with_any(Str text, const char *const *prefixes) {
    for (; *prefixes != nullptr; prefixes++) {
        if (str_starts_with(text, str_from_cstr(*prefixes))) {
            return true;
        }
    }
    return false;
}

/* The entries the package keeps: under `strip`, minus the excluded prefixes. */
static Vec wanted_entries(Arena *arena, const ToolchainPackage *package, const ZipArchive *zip,
                          uint64_t *total) {
    Vec wanted;
    vec_init(&wanted, arena, sizeof(const ZipEntry *));
    Str strip = str_from_cstr(package->strip);
    *total = 0;
    for (size_t i = 0; i < zip->entries.count; i++) {
        const ZipEntry *entry = vec_at(&zip->entries, i);
        if (!str_starts_with(entry->name, strip)) {
            continue;
        }
        Str relative = str_slice(entry->name, strip.length, entry->name.length);
        if (!starts_with_any(relative, package->exclude)) {
            *(const ZipEntry **)vec_push(&wanted) = entry;
            *total += entry->size;
        }
    }
    return wanted;
}

/* Writes one entry below `part`, refusing a name that would land outside it. */
static bool extract_entry(Arena *arena, const ZipArchive *zip, const ZipEntry *entry,
                          Str relative, Str part, Str archive, Error *error) {
    Str target = file_full_path(arena, file_join(arena, part, windows_path(arena, relative)));
    Str base = file_full_path(arena, part);
    Str inner = str_format(arena, "%.*s\\", STR_PRINT(base));
    if (!str_equal(target, base) && !str_starts_with(target, inner)) {
        error_set(error, "%.*s: caminho fora da pasta: %.*s", STR_PRINT(archive),
                  STR_PRINT(entry->name));
        return false;
    }
    if (str_ends_with(entry->name, STR_LIT("/"))) {
        return file_make_folders(target, error);
    }
    Arena scratch;
    arena_init(&scratch, 1 << 20);
    Str contents;
    bool ok = file_make_folders(file_folder_of(target), error)
              && zip_read(&scratch, zip, entry, &contents, error)
              && file_write_all(target, contents, error);
    arena_free(&scratch);
    return ok;
}

static Str marker_text(Arena *arena, const ToolchainPackage *package) {
    Value *marker = value_new_object(arena);
    value_object_set(marker, STR_LIT("key"), value_new_string(arena, str_from_cstr(package->key)));
    value_object_set(marker, STR_LIT("version"),
                     value_new_string(arena, str_from_cstr(package->version)));
    value_object_set(marker, STR_LIT("sha256"),
                     value_new_string(arena, str_from_cstr(package->sha256)));
    value_object_set(marker, STR_LIT("url"), value_new_string(arena, str_from_cstr(package->url)));
    StrBuilder text;
    str_builder_init(&text, arena);
    json_write(&text, marker, 1);
    return windows_lines(arena, str_builder_result(&text));
}

/* The tools of the package that the extracted folder lacks, as "a, b"; empty if none. */
static Str missing_tools(Arena *arena, const ToolchainPackage *package, Str folder) {
    StrBuilder missing;
    str_builder_init(&missing, arena);
    for (const ToolchainTool *tool = package->tools; tool->tool != nullptr; tool++) {
        if (!file_exists(inside(arena, folder, tool->path))) {
            if (missing.length > 0) {
                str_builder_append(&missing, STR_LIT(", "));
            }
            str_builder_append(&missing, str_from_cstr(tool->path));
        }
    }
    return str_builder_result(&missing);
}

static bool extract_all(Arena *arena, Reporter *reporter, const ZipArchive *zip, Str part,
                        Str archive, Error *error) {
    const ToolchainPackage *package = reporter->package;
    uint64_t total;
    Vec wanted = wanted_entries(arena, package, zip, &total);
    uint64_t done = 0;
    size_t strip_length = strlen(package->strip);
    for (size_t i = 0; i < wanted.count; i++) {
        const ZipEntry *entry = *(const ZipEntry **)vec_at(&wanted, i);
        Str relative = str_slice(entry->name, strip_length, entry->name.length);
        if (relative.length == 0) {
            continue;
        }
        if (!extract_entry(arena, zip, entry, relative, part, archive, error)) {
            return false;
        }
        done += entry->size;
        report(reporter, done, total, false);
    }
    Str missing = missing_tools(arena, package, part);
    if (missing.length > 0) {
        error_set(error, "%.*s: faltam %.*s no pacote", STR_PRINT(archive), STR_PRINT(missing));
        return false;
    }
    return file_write_all(file_join(arena, part, str_from_cstr(MARKER)),
                          marker_text(arena, package), error);
}

/* A package whose download is the program itself: it takes the place of the first tool. */
static bool place_program(Arena *arena, const ToolchainPackage *package, Str bytes, Str part,
                          Error *error) {
    Str program = inside(arena, part, package->tools[0].path);
    return file_make_folders(file_folder_of(program), error)
           && file_write_all(program, bytes, error)
           && file_write_all(file_join(arena, part, str_from_cstr(MARKER)),
                             marker_text(arena, package), error);
}

/* Extracts the archive into `destination` through `destination.part`. */
static bool extract(Arena *arena, Reporter *reporter, Str archive, Str destination,
                    Error *error) {
    Str part = str_format(arena, "%.*s.part", STR_PRINT(destination));
    Str name = file_name_of(archive);
    Str bytes;
    ZipArchive zip;
    reporter->phase = TOOLCHAIN_EXTRACTING;
    reporter->last_report = -1.0;
    if (!file_remove_tree(part, error) || !file_read_all(arena, archive, &bytes, error)) {
        return false;
    }
    if (str_ends_with(name, STR_LIT(".exe"))) {
        return place_program(arena, reporter->package, bytes, part, error)
               && file_remove_tree(destination, error) && file_replace(part, destination, error);
    }
    if (!zip_open(arena, bytes, &zip, error)) {
        return false;
    }
    if (!extract_all(arena, reporter, &zip, part, name, error)) {
        Error ignored;
        (void)file_remove_tree(part, &ignored);
        return false;
    }
    uint64_t total;
    (void)wanted_entries(arena, reporter->package, &zip, &total);
    if (!file_remove_tree(destination, error) || !file_replace(part, destination, error)) {
        return false;
    }
    report(reporter, total, total, true);
    return true;
}

/* ------------------------------------------------------------------ licenses */

static void append_line(StrBuilder *text, Str line) {
    str_builder_append(text, line);
    str_builder_append_char(text, '\n');
}

/* licenses\README.txt: license and source of each package, plus the license files that came
   in them. */
static bool write_licenses(Arena *arena, const ToolchainInstall *install, Error *error) {
    Str folder = file_join(arena, install->root, STR_LIT("licenses"));
    if (!file_make_folders(folder, error)) {
        return false;
    }
    StrBuilder text;
    str_builder_init(&text, arena);
    append_line(&text, STR_LIT("Tools downloaded by asmdbg (each archive pinned by SHA256). "
                               "They are separate programs that"));
    append_line(&text, STR_LIT("asmdbg runs; they are not part of asmdbg's code."));
    append_line(&text, STR_LIT(""));
    for (size_t i = 0; i < install->package_count; i++) {
        const ToolchainPackage *package = &install->packages[i];
        append_line(&text, str_format(arena, "%s %s", package->title, package->version));
        append_line(&text, str_format(arena, "  archive: %s", package->url));
        append_line(&text, str_format(arena, "  sha256:  %s", package->sha256));
        append_line(&text, str_format(arena, "  license: %s (%s)", package->license,
                                      package->license_url));
        append_line(&text, str_format(arena, "  source:  %s", package->source_url));
        for (const char *const *component = package->components; *component != nullptr;
             component++) {
            append_line(&text, str_format(arena, "  - %s", *component));
        }
        Str package_folder = toolchain_package_folder(arena, package, install->root);
        for (const char *const *file = package->license_files; *file != nullptr; file++) {
            Str source = inside(arena, package_folder, *file);
            Str contents;
            Error ignored;
            if (!file_read_all(arena, source, &contents, &ignored)) {
                continue;
            }
            Str copy = str_format(arena, "%s-%.*s", package->key, STR_PRINT(file_name_of(source)));
            if (!file_write_all(file_join(arena, folder, copy), contents, error)) {
                return false;
            }
            append_line(&text, str_format(arena, "  license text: %.*s", STR_PRINT(copy)));
        }
        append_line(&text, STR_LIT(""));
    }
    Str readme = str_builder_result(&text);
    readme.length -= 1;                 /* lines joined by '\n': none after the last */
    return file_write_all(file_join(arena, folder, STR_LIT("README.txt")),
                          windows_lines(arena, readme), error);
}

/* ------------------------------------------------------------------ installing */

/* Downloads and extracts one package. The archive is read whole into memory (the MinGW one
   is about 270 MB), so the work gets an arena of its own, freed before the next package. */
static bool install_package(const ToolchainInstall *install, const ToolchainPackage *package,
                            Error *error) {
    Arena work;
    arena_init(&work, 1 << 20);
    Reporter reporter = { .install = install, .package = package, .last_report = -1.0 };
    Str archive;
    bool ok = download(&work, &reporter, file_join(&work, install->root, STR_LIT("downloads")),
                       &archive, error)
              && extract(&work, &reporter, archive,
                         toolchain_package_folder(&work, package, install->root), error);
    if (ok) {
        FileProblem problem;
        (void)file_delete(archive, &problem);
        reporter.phase = TOOLCHAIN_INSTALLED;
        report(&reporter, 1, 1, true);
    }
    arena_free(&work);
    return ok;
}

bool toolchain_install(Arena *arena, const ToolchainInstall *install, const Vec *keys,
                       Vec *installed, Error *error) {
    vec_init(installed, arena, sizeof(Str));
    size_t count = keys->count > 0 ? keys->count : install->package_count;
    for (size_t i = 0; i < count; i++) {
        const ToolchainPackage *package = &install->packages[i];
        if (keys->count > 0) {
            Str key = *(Str *)vec_at(keys, i);
            package = toolchain_package_find(install, key);
            if (package == nullptr) {
                error_set(error, "pacote desconhecido: %.*s", STR_PRINT(key));
                return false;
            }
        }
        if (toolchain_package_is_installed(arena, package, install->root)) {
            continue;
        }
        if (!install_package(install, package, error)) {
            return false;
        }
        *(Str *)vec_push(installed) = str_from_cstr(package->key);
    }
    return write_licenses(arena, install, error);
}

Str toolchain_human_size(Arena *arena, uint64_t bytes) {
    if (bytes >= 1048576) {
        return str_format(arena, "%.0f MB", (double)bytes / 1048576.0);
    }
    return str_format(arena, "%.0f KB", (double)bytes / 1024.0);
}
