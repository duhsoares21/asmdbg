# Build of the asmdbg core in C. See docs/ESTILO_C.md, section 12.
#
# During the migration the executable is called asmdbg-core so it is never mistaken for the
# Python version; it takes the final name in phase C8.
cmake_minimum_required(VERSION 3.28)
project(asmdbg_core VERSION 0.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_options(
    -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wvla
    $<$<CONFIG:Debug>:-Werror>
)

# base: the building blocks every other part of the core uses (phase C1).
add_library(asmdbg_base STATIC
    base/arena.c
    base/clock.c
    base/console.c
    base/error.c
    base/file.c
    base/glob.c
    base/http.c
    base/inflate.c
    base/json.c
    base/map.c
    base/process.c
    base/sha256.c
    base/str.c
    base/thread.c
    base/toml.c
    base/value.c
    base/vec.c
    base/win32.c
    base/zip.c
)
target_include_directories(asmdbg_base PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# WinHTTP for downloads, CNG (bcrypt) for SHA-256: both ship with Windows.
target_link_libraries(asmdbg_base PUBLIC winhttp bcrypt)

# nasm: reading NASM sources as the assembler sees them (phase C3).
add_library(asmdbg_nasm STATIC
    nasm/directives.c
    nasm/eval.c
    nasm/expr.c
    nasm/keywords.c
    nasm/listing.c
    nasm/objfile.c
    nasm/overlay.c
    nasm/parser.c
    nasm/preprocess.c
    nasm/registers.c
    nasm/reserved.c
    nasm/srcmap.c
    nasm/symbols.c
    nasm/text.c
    nasm/unit.c
)
target_link_libraries(asmdbg_nasm PUBLIC asmdbg_base)

# dos: the emulated PC that runs DOS programs (phase C2).
add_library(asmdbg_dos STATIC
    dos/alu.c
    dos/bios.c
    dos/cp437.c
    dos/cpu.c
    dos/devices.c
    dos/disasm.c
    dos/font.c
    dos/history.c
    dos/kernel.c
    dos/machine.c
    dos/mz.c
    dos/omf.c
    dos/program.c
    dos/session.c
    dos/srcmap.c
)
# dos/program builds the source map from NASM units: dos sits above nasm.
target_link_libraries(asmdbg_dos PUBLIC asmdbg_nasm asmdbg_base)

# analysis: the static analysis of a project and its reports (phase C4).
add_library(asmdbg_analysis STATIC
    analysis/abi.c
    analysis/access.c
    analysis/catalog.c
    analysis/cfg.c
    analysis/check.c
    analysis/dos.c
    analysis/effects.c
    analysis/finding.c
    analysis/flow.c
    analysis/hygiene.c
    analysis/includes.c
    analysis/liveness.c
    analysis/memory.c
    analysis/mnemonics.c
    analysis/program.c
    analysis/project.c
    analysis/prototypes.c
    analysis/regset.c
    analysis/resources.c
    analysis/sections.c
    analysis/report.c
    analysis/stack.c
    analysis/suppress.c
    analysis/values.c
)
target_link_libraries(asmdbg_analysis PUBLIC asmdbg_nasm asmdbg_base)

# toolchain: the tools asmdbg downloads, the builds made with them and new projects (phase C8).
add_library(asmdbg_toolchain STATIC
    toolchain/cli.c
    toolchain/cmake_build.c
    toolchain/dos_build.c
    toolchain/new_project.c
    toolchain/packages.c
    toolchain/project_cmake.c
    toolchain/project_sources.c
    toolchain/rc_wrap.c
    toolchain/toolset.c
)
# The DOS build reads the project settings and links with dos/omf.
target_link_libraries(asmdbg_toolchain PUBLIC asmdbg_analysis asmdbg_dos asmdbg_base)

# gdb: debugging x86-64 programs through gdb's machine interface (phase C5).
add_library(asmdbg_gdb STATIC
    gdb/aligncheck.c
    gdb/client.c
    gdb/explain.c
    gdb/mi.c
    gdb/runner.c
    gdb/session.c
    gdb/srcmap.c
)
# The crash explanation and the stack walk use the static analysis: gdb sits above it. Its gdb
# and DLLs come from the toolchain.
target_link_libraries(asmdbg_gdb PUBLIC asmdbg_toolchain asmdbg_analysis asmdbg_nasm asmdbg_base)

# docs: the offline documentation: pinned sources, downloads, zip archives, the HTML reader,
# the page model and the importers, the build of the index, the index and its search (C7).
add_library(asmdbg_docs STATIC
    docs/build.c
    docs/c_prototype.c
    docs/c_text.c
    docs/c_types.c
    docs/call_example.c
    docs/cppreference.c
    docs/fetch.c
    docs/fulltext.c
    docs/html.c
    docs/html_blocks.c
    docs/index.c
    docs/markdown.c
    docs/mediawiki.c
    docs/msdos.c
    docs/nasm_manual.c
    docs/rbil.c
    docs/sdl_wiki.c
    docs/source_page.c
    docs/sources.c
    docs/text.c
    docs/unicode61.c
    docs/win32_api.c
    docs/win32_docs.c
    docs/win32_markdown.c
)
# The DOS documents are code page 437 text: docs reads them with dos/cp437.
target_link_libraries(asmdbg_docs PUBLIC asmdbg_dos asmdbg_nasm asmdbg_base)

# server: the JSON server the UI talks to, navigation and completion (phase C6).
add_library(asmdbg_server STATIC
    server/autodetect.c
    server/bridge.c
    server/complete.c
    server/debugging.c
    server/documentation.c
    server/dos_debugging.c
    server/navigate.c
    server/protocol.c
    server/serve.c
    server/server.c
    server/workspace.c
)
# The version the server says hello with: the asmdbg release (pyproject.toml), which the UI
# shows; asmdbg-core keeps its own until the Python version is retired (phase C8).
target_compile_definitions(asmdbg_server PRIVATE ASMDBG_VERSION="0.4.1")
target_link_libraries(asmdbg_server PUBLIC asmdbg_gdb asmdbg_toolchain asmdbg_dos asmdbg_analysis
    asmdbg_nasm asmdbg_docs asmdbg_base)

# The console that outlives the debugged program (phase C5); only base.
add_executable(asmdbg-console-host console_host.c)
target_link_libraries(asmdbg-console-host PRIVATE asmdbg_base)

add_executable(asmdbg-core main.c)
target_link_libraries(asmdbg-core PRIVATE asmdbg_server asmdbg_docs)
target_compile_definitions(asmdbg-core PRIVATE
    ASMDBG_CORE_VERSION="${PROJECT_VERSION}"
)

enable_testing()
add_subdirectory(tests)
