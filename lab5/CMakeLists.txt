if(NOT APPLE)
    message(WARNING "Lab 5 currently uses macOS .dylib paths")
    return()
endif()

add_library(lab5_lib1 SHARED lib1/lib1.c)
add_library(lab5_lib2 SHARED lib2/lib2.c)

set_target_properties(lab5_lib1 PROPERTIES
    PREFIX ""
    OUTPUT_NAME lib1
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/lib1
)
set_target_properties(lab5_lib2 PROPERTIES
    PREFIX ""
    OUTPUT_NAME lib2
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/lib2
)

add_executable(lab5_program1 program1.c)
target_link_libraries(lab5_program1 PRIVATE lab5_lib1)
target_include_directories(lab5_program1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(lab5_program1 PROPERTIES
    OUTPUT_NAME program1
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    BUILD_RPATH "@loader_path/lib1"
)

add_executable(lab5_program2 program2.c)
set_target_properties(lab5_program2 PROPERTIES
    OUTPUT_NAME program2
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
add_dependencies(lab5_program2 lab5_lib1 lab5_lib2)

add_executable(lab5_test_lib1 lib1/test_lib1.c)
target_link_libraries(lab5_test_lib1 PRIVATE lab5_lib1)
set_target_properties(lab5_test_lib1 PROPERTIES
    OUTPUT_NAME test_lib1
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/lib1
    BUILD_RPATH "@loader_path"
)

add_executable(lab5_test_lib2 lib2/test_lib2.c)
target_link_libraries(lab5_test_lib2 PRIVATE lab5_lib2)
set_target_properties(lab5_test_lib2 PROPERTIES
    OUTPUT_NAME test_lib2
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/lib2
    BUILD_RPATH "@loader_path"
)
