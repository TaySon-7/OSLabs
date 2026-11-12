add_executable(parent src/parent.c)
add_executable(child src/child.c)

add_dependencies(parent child)
