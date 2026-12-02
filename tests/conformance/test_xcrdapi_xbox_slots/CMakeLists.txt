# Xbox DirectStorage slots as dstorage_xs.h declares them (#769).
add_executable(test_xcrdapi_xbox_slots main.cpp)
target_include_directories(test_xcrdapi_xbox_slots PRIVATE "${BX_ABI_INCLUDE_DIR}" "${BX_ROOT_DIR}/shims/xcrdapi/dstorage")
target_link_libraries(test_xcrdapi_xbox_slots PRIVATE xcrdapi bx_runtime_veh kernel32)
