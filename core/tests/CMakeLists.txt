# C tests of the core (docs/ESTILO_C.md, section 11): one executable per module, run by CTest.

set(MODULE_TESTS app_folder arena str vec map intern value json toml file glob process thread inflate zip vector_state)
foreach(module IN LISTS MODULE_TESTS)
    add_executable(test_${module} test_${module}.c)
    target_link_libraries(test_${module} PRIVATE asmdbg_base)
    add_test(NAME ${module} COMMAND test_${module})
endforeach()

set(DOS_MODULE_TESTS dos_alu dos_cpu dos_devices dos_cp437 dos_history dos_mz dos_font
    dos_machine dos_omf dos_srcmap dos_session dos_flow)
foreach(module IN LISTS DOS_MODULE_TESTS)
    add_executable(test_${module} test_${module}.c)
    target_link_libraries(test_${module} PRIVATE asmdbg_dos)
    add_test(NAME ${module} COMMAND test_${module})
endforeach()
set(NASM_MODULE_TESTS nasm_text nasm_registers nasm_expr nasm_directives nasm_parser nasm_unit
    nasm_srcmap)
foreach(module IN LISTS NASM_MODULE_TESTS)
    add_executable(test_${module} test_${module}.c)
    target_link_libraries(test_${module} PRIVATE asmdbg_nasm)
    add_test(NAME ${module} COMMAND test_${module})
endforeach()

target_compile_definitions(test_nasm_directives PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_nasm_unit PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_dos_machine PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_dos_session PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_dos_flow PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")

add_executable(test_timeflow test_timeflow.c)
target_link_libraries(test_timeflow PRIVATE asmdbg_timeflow)
add_test(NAME timeflow COMMAND test_timeflow)
add_executable(test_timeflow_index test_timeflow_index.c)
target_link_libraries(test_timeflow_index PRIVATE asmdbg_timeflow)
add_test(NAME timeflow_index COMMAND test_timeflow_index)
add_executable(test_timeflow_compare test_timeflow_compare.c)
target_link_libraries(test_timeflow_compare PRIVATE asmdbg_timeflow)
add_test(NAME timeflow_compare COMMAND test_timeflow_compare)
add_executable(test_timeflow_x64 test_timeflow_x64.c)
target_link_libraries(test_timeflow_x64 PRIVATE asmdbg_timeflow_x64)
add_test(NAME timeflow_x64 COMMAND test_timeflow_x64)
add_executable(test_timeflow_gas test_timeflow_gas.c)
target_link_libraries(test_timeflow_gas PRIVATE asmdbg_timeflow_x64)
add_test(NAME timeflow_gas COMMAND test_timeflow_gas)
add_executable(test_tflow test_tflow.c)
target_link_libraries(test_tflow PRIVATE asmdbg_timeflow)
target_compile_definitions(test_tflow PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME tflow COMMAND test_tflow)
add_executable(test_timeflow_screens test_timeflow_screens.c)
target_link_libraries(test_timeflow_screens PRIVATE asmdbg_timeflow)
target_compile_definitions(test_timeflow_screens PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME timeflow_screens COMMAND test_timeflow_screens)

target_compile_definitions(test_file PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_glob PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")

# The program test_process starts to check arguments, streams and exit codes.
add_executable(process_child process_child.c)
target_link_libraries(process_child PRIVATE shell32)
add_dependencies(test_process process_child)
target_compile_definitions(test_process PRIVATE PROCESS_CHILD="$<TARGET_FILE:process_child>")

# Used by tests/test_core_base.py to compare JSON and TOML handling with Python's.
add_executable(value_tool value_tool.c)
target_link_libraries(value_tool PRIVATE asmdbg_base)

# Used by tests/test_core_dos_cpu.py to compare the C CPU with the Python one.
add_executable(dos_cpu_tool dos_cpu_tool.c)
target_link_libraries(dos_cpu_tool PRIVATE asmdbg_dos)

# Used by tests/test_core_dos_cpu.py to compare the C disassembler with the Python one.
add_executable(dos_disasm_tool dos_disasm_tool.c)
target_link_libraries(dos_disasm_tool PRIVATE asmdbg_dos)

# Used by tests/test_core_dos_machine.py to compare the C machine with the Python one.
add_executable(dos_machine_tool dos_machine_tool.c)
target_link_libraries(dos_machine_tool PRIVATE asmdbg_dos)

# Used by tests/test_core_dos_omf.py to compare the C linker with the Python one.
add_executable(dos_omf_tool dos_omf_tool.c)
target_link_libraries(dos_omf_tool PRIVATE asmdbg_dos)

# Used by tests/test_core_dos_srcmap.py to compare the C source map with the Python one.
add_executable(dos_srcmap_tool dos_srcmap_tool.c)
target_link_libraries(dos_srcmap_tool PRIVATE asmdbg_dos)

# Used by tests/test_core_dos_session.py to compare the C session with the Python one.
add_executable(dos_session_tool dos_session_tool.c)
target_link_libraries(dos_session_tool PRIVATE asmdbg_dos)

# Used by tests/test_core_nasm.py to compare the C front end with the Python one.
add_executable(nasm_tool nasm_tool.c)
target_link_libraries(nasm_tool PRIVATE asmdbg_nasm)

set(ANALYSIS_MODULE_TESTS analysis_project analysis_prototypes)
foreach(module IN LISTS ANALYSIS_MODULE_TESTS)
    add_executable(test_${module} test_${module}.c)
    target_link_libraries(test_${module} PRIVATE asmdbg_analysis)
    target_compile_definitions(test_${module} PRIVATE TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME ${module} COMMAND test_${module})
endforeach()

# Used by tests/test_core_analysis.py to compare the C analysis with the Python one.
add_executable(analysis_tool analysis_tool.c)
target_link_libraries(analysis_tool PRIVATE asmdbg_analysis)

# Used by tests/test_core_gdb.py to compare the C gdb side with the Python one.
add_executable(gdb_tool gdb_tool.c)
target_link_libraries(gdb_tool PRIVATE asmdbg_gdb)

set(DOCS_MODULE_TESTS docs_html docs_source_page docs_call_example)
foreach(module IN LISTS DOCS_MODULE_TESTS)
    add_executable(test_${module} test_${module}.c)
    target_link_libraries(test_${module} PRIVATE asmdbg_docs)
    add_test(NAME ${module} COMMAND test_${module})
endforeach()

# Used by tests/test_core_toolchain.py to compare the C toolchain with the Python one.
add_executable(toolchain_tool toolchain_tool.c)
target_link_libraries(toolchain_tool PRIVATE asmdbg_toolchain)

add_executable(test_microsoft_store test_microsoft_store.c)
target_link_libraries(test_microsoft_store PRIVATE asmdbg_license)
add_test(NAME microsoft_store COMMAND test_microsoft_store)

# Used by tests/test_core_license.py: the license against the fake server, at any date.
add_executable(license_tool license_tool.c)
target_link_libraries(license_tool PRIVATE asmdbg_license)

# Used by tests/test_core_docs.py to compare the C documentation side with the Python one.
add_executable(docs_tool docs_tool.c)
target_link_libraries(docs_tool PRIVATE asmdbg_docs)
