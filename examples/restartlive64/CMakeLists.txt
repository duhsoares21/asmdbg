cmake_minimum_required(VERSION 3.20)

# Formato dos objetos do NASM (antes do project(), que habilita a linguagem ASM_NASM)
if(CMAKE_HOST_WIN32)
    set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)
else()
    set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)
endif()

project(restartlive64 LANGUAGES C ASM_NASM)

# Fontes: todo .asm e .c de src/ (arquivo novo entra no build sem editar este arquivo;
# CONFIGURE_DEPENDS refaz a lista a cada build)
file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.asm"
    "${CMAKE_SOURCE_DIR}/src/*.c")
add_executable(restartlive64 ${PROJECT_SOURCES})
# linka pelo gcc mesmo so com .asm: entram a CRT e a libc (main e chamada pela CRT)
set_target_properties(restartlive64 PROPERTIES LINKER_LANGUAGE C)

# NASM: includes/ no caminho do %include
target_compile_options(restartlive64 PRIVATE
    $<$<COMPILE_LANGUAGE:ASM_NASM>:-I${CMAKE_SOURCE_DIR}/includes/>)

if(NOT WIN32)
    message(FATAL_ERROR "este projeto foi criado so para Windows")
endif()
# Windows (MinGW-w64): -DWIN32 para os %ifdef dos .asm
target_compile_options(restartlive64 PRIVATE $<$<COMPILE_LANGUAGE:ASM_NASM>:-DWIN32>)
