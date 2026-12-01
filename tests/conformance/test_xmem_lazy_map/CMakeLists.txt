# Pages of an XMEM_MAPPABLE reservation are mapped on their first touch (#754).
add_executable(test_xmem_lazy_map main.cpp)
target_include_directories(test_xmem_lazy_map PRIVATE "${BX_ABI_INCLUDE_DIR}")
target_link_libraries(test_xmem_lazy_map PRIVATE xmem kernel32)
