find_package(PkgConfig REQUIRED)
pkg_check_modules(ZeroMQ REQUIRED IMPORTED_TARGET libzmq)

add_executable(lab6_8_controller
    src/controller.c
    src/process_utils.c
    src/protocol.c
    src/zmq_utils.c
)

add_executable(lab6_8_node
    src/calculation_node.c
    src/process_utils.c
    src/protocol.c
    src/zmq_utils.c
)

add_dependencies(lab6_8_controller lab6_8_node)

target_link_libraries(lab6_8_controller PRIVATE PkgConfig::ZeroMQ)
target_link_libraries(lab6_8_node PRIVATE PkgConfig::ZeroMQ)

target_compile_options(lab6_8_controller PRIVATE -Wall -Wextra -Wpedantic)
target_compile_options(lab6_8_node PRIVATE -Wall -Wextra -Wpedantic)

set_target_properties(lab6_8_controller PROPERTIES OUTPUT_NAME controller)
set_target_properties(lab6_8_node PROPERTIES OUTPUT_NAME calculation_node)

if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        configure_file(
            tests/integration_test.py
            integration_test.py
            COPYONLY
        )
        add_test(
            NAME lab6_8_integration
            COMMAND
                Python3::Interpreter
                integration_test.py
                $<TARGET_FILE:lab6_8_controller>
        )
        set_tests_properties(lab6_8_integration PROPERTIES TIMEOUT 30)
    endif()
endif()
