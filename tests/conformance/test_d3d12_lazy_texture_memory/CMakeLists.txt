# Read-only placed textures get host memory at first use, and a title's GPU copy into one keeps its
# data (#782). Needs a host with the Xbox-layout device interface; skips without.
add_executable(test_d3d12_lazy_texture_memory main.cpp)
target_compile_definitions(test_d3d12_lazy_texture_memory PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_link_libraries(test_d3d12_lazy_texture_memory PRIVATE d3d12_xs kernel32 uuid)
