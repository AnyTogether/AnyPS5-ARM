add_test_executable(agc_opcode_refusal_tests EXCLUDE_FROM_ALL tests/OpcodeRefusal.cpp)
target_link_libraries(agc_opcode_refusal_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_opcode_refusal_tests PROPERTIES CXX_EXTENSIONS OFF)
configure_windows_unwind(agc_opcode_refusal_tests)

if(BUILD_TESTING)
    set_target_properties(agc_opcode_refusal_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_opcode_refusal COMMAND agc_opcode_refusal_tests)
    if(WIN32)
        set_tests_properties(agc_opcode_refusal PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
