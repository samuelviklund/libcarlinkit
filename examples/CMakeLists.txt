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

# Record - write the messages of a session to a file
add_executable(carlinkit_record record.c)
target_link_libraries(carlinkit_record PRIVATE carlinkit)

# Reconnect test - stress test for connect/disconnect cycles
add_executable(carlinkit_reconnect_test reconnect_test.c)
target_link_libraries(carlinkit_reconnect_test PRIVATE carlinkit)

# Player - show the video, play the audio and send touch input
find_package(SDL3 QUIET CONFIG)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(AVCODEC QUIET IMPORTED_TARGET libavcodec libavutil)
endif()
if(SDL3_FOUND AND AVCODEC_FOUND)
    add_executable(carlinkit_player player.c)
    target_link_libraries(carlinkit_player PRIVATE carlinkit SDL3::SDL3
        PkgConfig::AVCODEC)
else()
    message(STATUS "carlinkit_player not built: needs SDL3 and FFmpeg (libavcodec)")
endif()

# Install examples
install(TARGETS carlinkit_simple carlinkit_dump
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
