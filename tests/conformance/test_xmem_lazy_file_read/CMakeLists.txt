# A title's own ReadFile into pages mapped but never touched (#754).
add_executable(test_xmem_lazy_file_read main.cpp)
target_link_libraries(test_xmem_lazy_file_read PRIVATE xmem kernel32)
