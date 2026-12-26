/*
 * toolchain/packages.h — the build and debug tools asmdbg downloads, and installing them.
 *
 * asmdbg builds and debugs with tools of its own, never with whatever is on PATH, so a build
 * does not change with what else is installed on the machine: MinGW-w64 (GCC, binutils, GDB),
 * CMake, Ninja and NASM. Each comes from an official release pinned by URL, version and
 * SHA-256, and goes to <toolchain>\<key>-<version>\. The archive is extracted into a ".part"
 * folder that takes the final name only at the end, with a marker file (.asmdbg-package.json)
 * holding the SHA-256 of the archive it came from; the downloaded archive is deleted
 * afterwards. licenses\README.txt says where each tool came from, its license and its source.
 *
 * Messages are the ones asmdbg/toolchain/packages.py writes, in Portuguese, because they
 * reach the user through the UI.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    const char *tool;           /* "gcc", "gdb", "cmake", "ninja", "nasm" */
    const char *path;           /* inside the package: "bin/gcc.exe" */
} ToolchainTool;

/* The lists end with a nullptr entry (for `tools`, one whose `tool` is nullptr). */
typedef struct {
    const char *key;
    const char *title;
    const char *version;
    const char *url;                    /* a .zip, or the program itself (.exe) */
    const char *sha256;
    uint64_t size;                      /* of the archive, shown before downloading */
    const char *strip;                  /* folder the archive puts everything in; "" if none */
    const ToolchainTool *tools;
    const char *const *bin_dirs;        /* folders that go on PATH (DLLs and helper tools) */
    const char *license;
    const char *license_url;
    const char *source_url;             /* required for the GPL tools */
    const char *const *components;      /* what the package bundles, with its sources */
    const char *const *exclude;         /* path prefixes (after strip) left out */
    const char *const *license_files;   /* copied to licenses\ */
} ToolchainPackage;

/* Every package asmdbg knows, in the order they are installed and listed. */
extern const ToolchainPackage TOOLCHAIN_PACKAGES[];
extern const size_t TOOLCHAIN_PACKAGE_COUNT;

/* The toolchain folder: ASMDBG_TOOLCHAIN_DIR when set, otherwise
   toolchain in asmdbg's folder (base/app_folder). */
Str toolchain_folder(Arena *arena);

/* <root>\<key>-<version>. */
Str toolchain_package_folder(Arena *arena, const ToolchainPackage *package, Str root);

/* Whether the package is in `root` from the pinned archive, with all its tools. */
bool toolchain_package_is_installed(Arena *arena, const ToolchainPackage *package, Str root);

/* A step of an installation, for the progress lines. */
typedef enum : uint8_t {
    TOOLCHAIN_DOWNLOADING,
    TOOLCHAIN_EXTRACTING,
    TOOLCHAIN_INSTALLED,
} ToolchainPhase;

typedef void ToolchainProgress(void *context, const ToolchainPackage *package,
                               ToolchainPhase phase, uint64_t done, uint64_t total);

/* What an installation works on: the packages it knows (TOOLCHAIN_PACKAGES, or others in the
   tests), the folder, and who hears the progress (`progress` may be nullptr). */
typedef struct {
    const ToolchainPackage *packages;
    size_t package_count;
    Str root;
    ToolchainProgress *progress;
    void *context;
} ToolchainInstall;

/* The package of `install` called `key`; nullptr when there is none. */
const ToolchainPackage *toolchain_package_find(const ToolchainInstall *install, Str key);

/* Installs the packages named in `keys` (Str), or all when `keys` is empty, skipping those
   already installed, then writes licenses\. The keys of the packages installed now go to
   `installed` (Str). */
[[nodiscard]] bool toolchain_install(Arena *arena, const ToolchainInstall *install,
                                     const Vec *keys, Vec *installed, Error *error);

/* "276 MB" or "285 KB": a size as the progress lines and the status show it. */
Str toolchain_human_size(Arena *arena, uint64_t bytes);
