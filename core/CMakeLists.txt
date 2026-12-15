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

add_executable(asmdbg-core main.c)
target_include_directories(asmdbg-core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(asmdbg-core PRIVATE
    ASMDBG_CORE_VERSION="${PROJECT_VERSION}"
)
