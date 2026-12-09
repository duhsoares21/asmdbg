# crashdemo com CMake: o asmdbg configura (cmake -G Ninja) e compila com as proprias ferramentas
# ou com as do CLion. O build.py continua para os testes (monta numa pasta temporaria).
cmake_minimum_required(VERSION 3.20)
project(crashdemo C ASM_NASM)
set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)
add_executable(crashdemo main.c game.asm)
