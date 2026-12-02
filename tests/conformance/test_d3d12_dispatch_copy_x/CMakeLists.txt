# DispatchX and CopyResourceX follow Dispatch and CopyResource. Needs a host with the Xbox-layout
# device interface; skips without.
add_executable(test_d3d12_dispatch_copy_x main.cpp)
target_compile_definitions(test_d3d12_dispatch_copy_x PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_link_libraries(test_d3d12_dispatch_copy_x PRIVATE d3d12_xs kernel32 uuid)
