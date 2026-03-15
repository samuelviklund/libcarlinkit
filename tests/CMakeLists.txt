cmake_minimum_required(VERSION 3.10)

add_executable(carlinkit_tests
    test_main.c
    test_config.c
    test_protocol.c
    test_queue.c
    test_errors.c
    test_json.c
    test_audio.c
    test_touch.c
    test_msg.c
    test_process.c
)

target_link_libraries(carlinkit_tests PRIVATE carlinkit)

# Tests need access to internal headers (protocol.h, internal.h)
target_include_directories(carlinkit_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

# Register with ctest
enable_testing()
add_test(NAME unit_tests COMMAND carlinkit_tests)
