cmake_minimum_required(VERSION 3.16)
project(AllocatorComparison C)

include(CTest)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

add_library(allocators STATIC src/allocator.c src/best_fit.c src/buddy.c)
target_include_directories(allocators PUBLIC src)
target_compile_options(allocators PRIVATE -Wall -Wextra -Wpedantic)

add_executable(allocator_bench src/benchmark.c)
target_link_libraries(allocator_bench PRIVATE allocators)
target_compile_options(allocator_bench PRIVATE -Wall -Wextra -Wpedantic)

if(BUILD_TESTING)
    add_executable(allocator_tests tests/test_allocator.c)
    target_link_libraries(allocator_tests PRIVATE allocators)
    target_compile_options(allocator_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME coursework_allocators COMMAND allocator_tests)
    add_test(NAME coursework_benchmark COMMAND allocator_bench --quick)
    set_tests_properties(coursework_benchmark PROPERTIES TIMEOUT 30)
endif()
