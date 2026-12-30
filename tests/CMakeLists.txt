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

# Lifecycle tests run against a fake libusb, so they need their own executable
add_executable(carlinkit_lifecycle_tests
    test_lifecycle.c
    test_framing.c
    test_session.c
    test_replay.c
    fake_usb.c
)
target_link_libraries(carlinkit_lifecycle_tests PRIVATE carlinkit_testlib)
# The replay test forms the events of a recording as the recorder writes them
target_include_directories(carlinkit_lifecycle_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../examples)
target_compile_definitions(carlinkit_lifecycle_tests PRIVATE
    RECORDINGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/recordings")
# Register with ctest
enable_testing()
add_test(NAME unit_tests COMMAND carlinkit_tests)
add_test(NAME lifecycle_tests COMMAND carlinkit_lifecycle_tests)
set_tests_properties(lifecycle_tests PROPERTIES TIMEOUT 120)
