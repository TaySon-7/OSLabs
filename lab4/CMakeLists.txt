if(NOT APPLE)
    message(WARNING "Lab 4 uses kqueue and is supported only on macOS/BSD")
    return()
endif()

add_executable(lab4_parent src/parent.c)
add_executable(lab4_child src/child.c)

target_include_directories(lab4_parent PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(lab4_child PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

set_target_properties(lab4_parent PROPERTIES
    OUTPUT_NAME parent
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
set_target_properties(lab4_child PROPERTIES
    OUTPUT_NAME child
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

add_dependencies(lab4_parent lab4_child)
