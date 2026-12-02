# A compute pipeline the host cannot make comes back as the logged null pipeline, and a dispatch
# with it is skipped (#722). Needs a host with the Xbox-layout device interface; skips without.
add_executable(test_d3d12_compute_placeholder main.cpp)
target_compile_definitions(test_d3d12_compute_placeholder PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_link_libraries(test_d3d12_compute_placeholder PRIVATE d3d12_xs kernel32 uuid)
