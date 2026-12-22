cmake_minimum_required(VERSION 3.20)

# Formato dos objetos do NASM (antes do project(), que habilita a linguagem ASM_NASM)
set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)

project(timeflowgui LANGUAGES C ASM_NASM)

if(NOT WIN32)
    message(FATAL_ERROR "este projeto foi criado so para Windows")
endif()

file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.asm"
    "${CMAKE_SOURCE_DIR}/src/*.c")
add_executable(timeflowgui ${PROJECT_SOURCES})
set_target_properties(timeflowgui PROPERTIES LINKER_LANGUAGE C)
target_link_libraries(timeflowgui PRIVATE user32 gdi32)
target_compile_options(timeflowgui PRIVATE $<$<COMPILE_LANGUAGE:ASM_NASM>:-DWIN32>)
