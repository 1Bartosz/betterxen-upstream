# Barrier, BeginRenderPass and WriteBufferImmediate must not hand the host a wrapper or a title address (#771).
add_executable(test_d3d12_forwarder_struct main.cpp)
target_compile_definitions(test_d3d12_forwarder_struct PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_link_libraries(test_d3d12_forwarder_struct PRIVATE d3d12_xs kernel32 uuid)
