# Synthetic conformance test: Xbox DirectStorage requests whose destination is an array of
# xmem.dll physical pages (DestinationIsPhysicalPages).
add_executable(test_xcrdapi_page_destination main.cpp)
target_compile_definitions(test_xcrdapi_page_destination PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_include_directories(test_xcrdapi_page_destination PRIVATE "${BX_ABI_INCLUDE_DIR}" "${BX_ROOT_DIR}/shims/xcrdapi/dstorage")
target_link_libraries(test_xcrdapi_page_destination PRIVATE xcrdapi xmem bx_runtime_veh kernel32)
