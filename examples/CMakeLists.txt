cmake_minimum_required(VERSION 3.10)

# Simple example - basic connection and streaming
add_executable(carlinkit_simple simple.c)
target_link_libraries(carlinkit_simple PRIVATE carlinkit)

# Dump example - dump video/audio to files
add_executable(carlinkit_dump dump.c)
target_link_libraries(carlinkit_dump PRIVATE carlinkit)

# Dongle info - print dongle information
add_executable(carlinkit_dongle_info dongle_info.c)
target_link_libraries(carlinkit_dongle_info PRIVATE carlinkit)

# Reconnect test - stress test for connect/disconnect cycles
add_executable(carlinkit_reconnect_test reconnect_test.c)
target_link_libraries(carlinkit_reconnect_test PRIVATE carlinkit)

# Install examples
install(TARGETS carlinkit_simple carlinkit_dump
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
