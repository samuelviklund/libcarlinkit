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

# Link the static twin (full symbols); it also exports the include paths
# for the public and internal headers.
target_link_libraries(carlinkit_tests PRIVATE carlinkit_testlib)

# Register with ctest
enable_testing()
add_test(NAME unit_tests COMMAND carlinkit_tests)
