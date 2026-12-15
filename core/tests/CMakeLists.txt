# C tests of the core (docs/ESTILO_C.md, section 11): one executable per module, run by CTest.

set(MODULE_TESTS arena str vec map value json toml)
foreach(module IN LISTS MODULE_TESTS)
    add_executable(test_${module} test_${module}.c)
    target_link_libraries(test_${module} PRIVATE asmdbg_base)
    add_test(NAME ${module} COMMAND test_${module})
endforeach()

