# Remapping part of a mapped run of physical pages leaves the run's other pages mapped (#729).
add_executable(test_xmem_remap_neighbours main.cpp)
target_link_libraries(test_xmem_remap_neighbours PRIVATE xmem kernel32)
