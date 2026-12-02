add_executable(test_xapu_signatures main.cpp)
target_include_directories(test_xapu_signatures PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../shims/audio")
target_link_libraries(test_xapu_signatures PRIVATE xapu kernel32)
