# Build of the asmdbg core in C. See docs/ESTILO_C.md, section 12.
#
# The executable is asmdbg.exe (asmdbg-core.exe until phase C8c retired the Python version).
# The version is the asmdbg release: the server says hello with it and the UI shows it.
cmake_minimum_required(VERSION 3.28)
project(asmdbg_core VERSION 0.8.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_options(
    -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wvla
    $<$<CONFIG:Debug>:-Werror>
)

# base: the building blocks every other part of the core uses (phase C1).
add_library(asmdbg_base STATIC
    base/app_folder.c
    base/arena.c
    base/clock.c
    base/compress.c
    base/console.c
    base/dialog.c
    base/error.c
    base/file.c
    base/glob.c
    base/http.c
    base/inflate.c
    base/intern.c
    base/json.c
    base/machine.c
    base/map.c
    base/process.c
    base/registry.c
    base/remote_thread.c
    base/shared_memory.c
    base/sha256.c
    base/signature.c
    base/signed_text.c
    base/store_app.c
    base/str.c
    base/thread.c
    base/toml.c
    base/value.c
    base/vec.c
    base/vector_state.c
    base/win32.c
    base/window_capture.c
    base/window_stream.c
    base/zip.c
)
target_include_directories(asmdbg_base PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# WinHTTP for downloads and the license server, CNG (bcrypt) for SHA-256 and signatures, the registry and message boxes, the
# compression API (cabinet), window captures (gdi32, dwmapi, runtimeobject; Direct3D is loaded
# when used) and the shell notice after a file association changes (shell32): all ship with
# Windows.
target_link_libraries(asmdbg_base PUBLIC winhttp bcrypt advapi32 user32 gdi32 dwmapi
    runtimeobject cabinet shell32)

# timeflow: TimeFlow recordings and the questions asked of them, for any machine (phase FX1a).
add_library(asmdbg_timeflow STATIC
    timeflow/align.c
    timeflow/compare.c
    timeflow/index.c
    timeflow/recording.c
    timeflow/replay.c
    timeflow/screens.c
    timeflow/tflow.c
)
target_link_libraries(asmdbg_timeflow PUBLIC asmdbg_base)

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
    nasm/shows_frame.c
    nasm/srcmap.c
    nasm/symbols.c
    nasm/text.c
    nasm/unit.c
)
target_link_libraries(asmdbg_nasm PUBLIC asmdbg_base)

# timeflow x64: the instrumentation of x86-64 NASM units and the reading of what the
# instrumented program records (phase FX3a). It reads NASM, so it sits above nasm.
add_library(asmdbg_timeflow_x64 STATIC
    timeflow/gas_instrument.c
    timeflow/gas_text.c
    timeflow/x64_emit.c
    timeflow/x64_instrument.c
    timeflow/x64_ring.c
)
target_link_libraries(asmdbg_timeflow_x64 PUBLIC asmdbg_nasm asmdbg_timeflow asmdbg_base)

# dos: the emulated PC that runs DOS programs (phase C2).
add_library(asmdbg_dos STATIC
    dos/alu.c
    dos/bios.c
    dos/cp437.c
    dos/cpu.c
    dos/devices.c
    dos/disasm.c
    dos/flow.c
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
# dos/flow feeds TimeFlow recordings: dos sits above timeflow.
target_link_libraries(asmdbg_dos PUBLIC asmdbg_nasm asmdbg_timeflow asmdbg_base)

# analysis: the static analysis of a project and its reports (phase C4).
add_library(asmdbg_analysis STATIC
    analysis/abi.c
    analysis/access.c
    analysis/catalog.c
    analysis/cfg.c
    analysis/c_compiler.c
    analysis/c_declarations.c
    analysis/c_lexer.c
    analysis/check.c
    analysis/dos.c
    analysis/effects.c
    analysis/facts.c
    analysis/finding.c
    analysis/flow.c
    analysis/frame_marker.c
    analysis/hygiene.c
    analysis/includes.c
    analysis/liveness.c
    analysis/loop_counter.c
    analysis/loop_graph.c
    analysis/loop_paths.c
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
    toolchain/language_servers.c
    toolchain/packages.c
    toolchain/project_cmake.c
    toolchain/project_sources.c
    toolchain/rc_wrap.c
    toolchain/server_installers.c
    toolchain/timeflow_build.c
    toolchain/toolset.c
)
# The DOS build reads the project settings and links with dos/omf.
target_link_libraries(asmdbg_toolchain PUBLIC asmdbg_analysis asmdbg_dos asmdbg_timeflow_x64
                      asmdbg_base)

# gdb: debugging x86-64 programs through gdb's machine interface (phase C5).
add_library(asmdbg_gdb STATIC
    gdb/aligncheck.c
    gdb/c_crash.c
    gdb/client.c
    gdb/explain.c
    gdb/mi.c
    gdb/runner.c
    gdb/session.c
    gdb/srcmap.c
    gdb/variables.c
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

# license: what the program that is sold asks for: on the site (phase CM7b1) a key and our
# server, on the Microsoft Store (CM7b2) the license Windows keeps. A build of the source has
# the values empty and asks for nothing; tools/build_dist.py and tools/build_store.py give them
# to the release of each channel.
set(ASMDBG_LICENSE_SERVER "" CACHE STRING "Base URL of the license server; empty: no license")
set(ASMDBG_LICENSE_PUBLIC_KEY "" CACHE STRING "The server's P-256 public key: X and Y, 128 hex digits")
set(ASMDBG_STORE_ID "" CACHE STRING "Product ID on the Microsoft Store; empty: not the copy of the Store")
if(ASMDBG_STORE_ID AND ASMDBG_LICENSE_SERVER)
    message(FATAL_ERROR "ASMDBG_STORE_ID and ASMDBG_LICENSE_SERVER are different channels")
endif()
if(ASMDBG_LICENSE_SERVER OR ASMDBG_LICENSE_PUBLIC_KEY)
    string(LENGTH "${ASMDBG_LICENSE_PUBLIC_KEY}" key_length)
    if(NOT key_length EQUAL 128 OR NOT ASMDBG_LICENSE_PUBLIC_KEY MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "ASMDBG_LICENSE_PUBLIC_KEY must be 128 lowercase hex digits")
    endif()
    # Plain HTTP only for the fake server of the tests.
    if(NOT ASMDBG_LICENSE_SERVER MATCHES "^(https://|http://127\\.0\\.0\\.1:).*[^/]$")
        message(FATAL_ERROR "ASMDBG_LICENSE_SERVER must be an https URL without a final slash")
    endif()
endif()
# update: new versions of the program sold on the site (phase CM7c), told by the same address and
# signed with a key of their own. Without the key the program does not look for updates.
set(ASMDBG_UPDATE_PUBLIC_KEY "" CACHE STRING "The P-256 public key of the updates: X and Y, 128 hex digits")
if(ASMDBG_UPDATE_PUBLIC_KEY)
    string(LENGTH "${ASMDBG_UPDATE_PUBLIC_KEY}" key_length)
    if(NOT key_length EQUAL 128 OR NOT ASMDBG_UPDATE_PUBLIC_KEY MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "ASMDBG_UPDATE_PUBLIC_KEY must be 128 lowercase hex digits")
    endif()
    if(NOT ASMDBG_LICENSE_SERVER)
        message(FATAL_ERROR "ASMDBG_UPDATE_PUBLIC_KEY needs ASMDBG_LICENSE_SERVER, where updates are published")
    endif()
endif()
add_library(asmdbg_license STATIC
    license/cli.c
    license/license.c
    license/microsoft_store.c
    license/store.c
    license/token.c
)
target_compile_definitions(asmdbg_license PRIVATE
    ASMDBG_VERSION="${PROJECT_VERSION}"
    ASMDBG_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    ASMDBG_STORE_ID="${ASMDBG_STORE_ID}"
    ASMDBG_LICENSE_SERVER="${ASMDBG_LICENSE_SERVER}"
    ASMDBG_LICENSE_PUBLIC_KEY="${ASMDBG_LICENSE_PUBLIC_KEY}")
target_link_libraries(asmdbg_license PUBLIC asmdbg_base)

add_library(asmdbg_update STATIC
    update/cli.c
    update/update.c
)
target_compile_definitions(asmdbg_update PRIVATE
    ASMDBG_VERSION="${PROJECT_VERSION}"
    ASMDBG_LICENSE_SERVER="${ASMDBG_LICENSE_SERVER}"
    ASMDBG_UPDATE_PUBLIC_KEY="${ASMDBG_UPDATE_PUBLIC_KEY}")
target_link_libraries(asmdbg_update PUBLIC asmdbg_base)

# server: the JSON server the UI talks to, navigation and completion (phase C6).
add_library(asmdbg_server STATIC
    server/autodetect.c
    server/c_navigate.c
    server/complete.c
    server/debugging.c
    server/documentation.c
    server/dos_debugging.c
    server/licensing.c
    server/navigate.c
    server/protocol.c
    server/serve.c
    server/server.c
    server/timeflow.c
    server/timeflow_browse.c
    server/timeflow_capture.c
    server/timeflow_compare.c
    server/timeflow_file.c
    server/timeflow_outside.c
    server/timeflow_rates.c
    server/timeflow_x64.c
    server/timeflow_x64_facts.c
    server/variables.c
    server/vector_registers.c
    server/workspace.c
)
target_compile_definitions(asmdbg_server PRIVATE ASMDBG_VERSION="${PROJECT_VERSION}")
target_link_libraries(asmdbg_server PUBLIC asmdbg_gdb asmdbg_toolchain asmdbg_dos asmdbg_analysis
    asmdbg_nasm asmdbg_docs asmdbg_license asmdbg_base)

# The console that outlives the debugged program (phase C5); only base.
add_executable(asmdbg-console-host console_host.c)
target_link_libraries(asmdbg-console-host PRIVATE asmdbg_base)

add_executable(asmdbg main.c)
target_link_libraries(asmdbg PRIVATE asmdbg_server asmdbg_docs asmdbg_update)
target_compile_definitions(asmdbg PRIVATE ASMDBG_VERSION="${PROJECT_VERSION}")

# The uninstaller the installer puts next to the UI as uninstall.exe (phase C8c); only base.
add_executable(asmdbg-uninstall WIN32 uninstall.c)
target_link_libraries(asmdbg-uninstall PRIVATE asmdbg_base)

enable_testing()
add_subdirectory(tests)
