# Xbox DirectStorage requests into title pages mapped but not yet touched (#754).
add_executable(test_xcrdapi_lazy_destination main.cpp)
target_compile_definitions(test_xcrdapi_lazy_destination PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_include_directories(test_xcrdapi_lazy_destination PRIVATE "${BX_ABI_INCLUDE_DIR}" "${BX_ROOT_DIR}/shims/xcrdapi/dstorage")
target_link_libraries(test_xcrdapi_lazy_destination PRIVATE xcrdapi xmem bx_runtime_veh kernel32)
