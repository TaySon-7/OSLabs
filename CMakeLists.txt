cmake_minimum_required(VERSION 3.16)
project(OSLabs C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

add_executable(parent parent.c)
add_executable(child child.c)
