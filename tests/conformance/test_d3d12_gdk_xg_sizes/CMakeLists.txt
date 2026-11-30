# A stand-in for the GDK's XG library with known answers, built as xg_xs.dll in its own folder so
# it never replaces the xg_xs shim beside the other DLLs. The test loads it by full path.
add_library(test_gdk_xg_fake SHARED fake_xg.cpp)
# Its import library goes to its own folder too, or it would replace the xg_xs shim's.
set_target_properties(test_gdk_xg_fake PROPERTIES OUTPUT_NAME xg_xs PREFIX ""
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/gdk_xg_fake"
                      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/gdk_xg_fake_lib")
target_link_libraries(test_gdk_xg_fake PRIVATE kernel32)

add_executable(test_d3d12_gdk_xg_sizes main.cpp)
target_compile_definitions(test_d3d12_gdk_xg_sizes PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
target_link_libraries(test_d3d12_gdk_xg_sizes PRIVATE d3d12_xs kernel32 uuid)
add_dependencies(test_d3d12_gdk_xg_sizes test_gdk_xg_fake)
