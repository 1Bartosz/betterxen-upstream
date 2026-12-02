add_executable(test_stub_caller main.cpp)
target_include_directories(test_stub_caller PRIVATE "${BX_ABI_INCLUDE_DIR}")
target_link_libraries(test_stub_caller PRIVATE bx_runtime_veh kernel32)
