# test_d3d12_console_texture_contents with every read-only texture made reserved, its memory mapped
# when its contents are first uploaded for a draw (#782). Same program, same expectations, plus the
# mappings in the log. Needs what that test needs; skips without.
add_executable(test_d3d12_console_texture_contents_reserved ../test_d3d12_console_texture_contents/main.cpp)
target_compile_definitions(test_d3d12_console_texture_contents_reserved PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS BX_TEST_RESERVED_TEXTURES)
target_link_libraries(test_d3d12_console_texture_contents_reserved PRIVATE d3d12_xs kernel32 uuid)
add_dependencies(test_d3d12_console_texture_contents_reserved test_texture_contents_fake_xg)
