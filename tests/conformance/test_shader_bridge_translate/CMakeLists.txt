# bx_shader_translate_pair in bx_shader_bridge.dll (#720). The bridge is the Rust-built DLL that
# scripts/build-shims.sh stages next to the shims, so the test loads it by name at run time.
add_executable(test_shader_bridge_translate main.cpp)
target_include_directories(test_shader_bridge_translate PRIVATE "${BX_ABI_INCLUDE_DIR}")
target_link_libraries(test_shader_bridge_translate PRIVATE kernel32)
