add_executable(test_veh_clwb_loop main.cpp)
target_include_directories(test_veh_clwb_loop PRIVATE "${BX_ABI_INCLUDE_DIR}")
target_link_libraries(test_veh_clwb_loop PRIVATE bx_runtime_veh kernel32)
