# AllocateFromCommandAllocatorX returns memory with the command list's lifetime (#806). Needs a host
# with the Xbox-layout device interface; skips without.
add_executable(test_d3d12_allocate_from_allocator main.cpp)
target_compile_definitions(test_d3d12_allocate_from_allocator PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_link_libraries(test_d3d12_allocate_from_allocator PRIVATE d3d12_xs kernel32 uuid)
