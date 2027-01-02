cmake_minimum_required(VERSION 3.10)

project(libcarlinkit
    VERSION 0.19.4
    DESCRIPTION "Carlinkit dongle communication library"
    LANGUAGES C
)

# Options
option(BUILD_SHARED_LIBS "Build shared library" ON)
option(BUILD_EXAMPLES "Build example programs" ON)
option(CARLINKIT_DEBUG "Enable debug logging" OFF)

# Set default build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler flags
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# For clang-tidy and editors: compile_commands.json in the build directory
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Warnings
add_compile_options(
    -Wall
    -Wextra
    -Wpedantic
    -Wformat=2
    -Wno-unused-parameter
    -Wshadow
    -Wwrite-strings
    -Wstrict-prototypes
    -Wold-style-definition
    -Wredundant-decls
    -Wnested-externs
    -Wmissing-include-dirs
)

# Sanitizers (opt-in): -DCARLINKIT_SANITIZE=address,undefined  or  thread
set(CARLINKIT_SANITIZE "" CACHE STRING
    "Build with sanitizers, e.g. 'address,undefined' or 'thread'")
if(CARLINKIT_SANITIZE)
    message(STATUS "Sanitizers: ${CARLINKIT_SANITIZE}")
    add_compile_options(-fsanitize=${CARLINKIT_SANITIZE}
                        -fno-sanitize-recover=all
                        -fno-omit-frame-pointer -g)
    string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=${CARLINKIT_SANITIZE}")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fsanitize=${CARLINKIT_SANITIZE}")
endif()

# Fuzzing (opt-in, needs Clang): -DCARLINKIT_FUZZ=ON, usually together with
# -DCARLINKIT_SANITIZE=address,undefined
option(CARLINKIT_FUZZ "Build libFuzzer harnesses" OFF)
if(CARLINKIT_FUZZ)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "CARLINKIT_FUZZ needs Clang (CC=clang)")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link)
    string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=fuzzer-no-link")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fsanitize=fuzzer-no-link")
endif()

# Debug options
if(CARLINKIT_DEBUG)
    add_compile_definitions(CARLINKIT_LOG_LEVEL=5)
else()
    add_compile_definitions(CARLINKIT_LOG_LEVEL=3)
endif()

# Find dependencies
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED libusb-1.0>=1.0.16)

# Threads
find_package(Threads REQUIRED)

# Library sources
set(CARLINKIT_SOURCES
    src/carlinkit.c
    src/hotplug.c
    src/info.c
    src/json.c
    src/usb.c
    src/queue.c
    src/protocol.c
    src/reader.c
    src/stats.c
)

# Library headers
set(CARLINKIT_HEADERS
    include/carlinkit/carlinkit.h
)

# Create library
add_library(carlinkit ${CARLINKIT_SOURCES})

# The library does byte math on what goes over the wire, where a conversion
# that changes a value should not pass unnoticed
set(CARLINKIT_CONVERSION_WARNINGS -Wconversion -Wsign-conversion)
target_compile_options(carlinkit PRIVATE ${CARLINKIT_CONVERSION_WARNINGS})

# Set library properties.  Before 1.0 a minor release may change the layout of
# the public structs, so each has its own SONAME.
set_target_properties(carlinkit PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    PUBLIC_HEADER "${CARLINKIT_HEADERS}"
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# Include directories
target_include_directories(carlinkit
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${LIBUSB_INCLUDE_DIRS}
)

# Link libraries
target_link_libraries(carlinkit
    PRIVATE
        ${LIBUSB_LIBRARIES}
        Threads::Threads
)

# Compiler definitions
target_compile_definitions(carlinkit
    PRIVATE
        _GNU_SOURCE
        CARLINKIT_BUILD
)

# Install rules
include(GNUInstallDirs)

install(TARGETS carlinkit
    EXPORT carlinkitTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/carlinkit
)

# pkg-config file
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/carlinkit.pc.in
    ${CMAKE_CURRENT_BINARY_DIR}/carlinkit.pc
    @ONLY
)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/carlinkit.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)

# CMake package config
install(EXPORT carlinkitTargets
    FILE carlinkitTargets.cmake
    NAMESPACE carlinkit::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/carlinkit
)

include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/carlinkitConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/carlinkitConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/carlinkit
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/carlinkitConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/carlinkitConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/carlinkitConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/carlinkit
)

# Tests
option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS OR CARLINKIT_FUZZ)
    # Non-installed static twin built with default visibility so the tests
    # can call internal helpers (json_member, carlinkit_process_*, ...)
    # that the shared library now hides. Compiles the sources a second time.
    add_library(carlinkit_testlib STATIC EXCLUDE_FROM_ALL ${CARLINKIT_SOURCES})
    set_target_properties(carlinkit_testlib PROPERTIES
        POSITION_INDEPENDENT_CODE ON)
    target_include_directories(carlinkit_testlib PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${LIBUSB_INCLUDE_DIRS}
    )
    target_link_libraries(carlinkit_testlib PUBLIC
        ${LIBUSB_LIBRARIES}
        Threads::Threads
    )
    target_compile_definitions(carlinkit_testlib PRIVATE _GNU_SOURCE CARLINKIT_BUILD)
    target_compile_options(carlinkit_testlib PRIVATE ${CARLINKIT_CONVERSION_WARNINGS})
    # The tests connect some fifty times, and each time wait for this
    target_compile_definitions(carlinkit_testlib PUBLIC CARLINKIT_RESET_SETTLE_MS=100
        CARLINKIT_CLOSE_SETTLE_MS=100)
endif()
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(CARLINKIT_FUZZ)
    add_subdirectory(tests/fuzz)
endif()

# Examples
if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# Summary
message(STATUS "")
message(STATUS "libcarlinkit ${PROJECT_VERSION}")
message(STATUS "")
message(STATUS "  Build type:     ${CMAKE_BUILD_TYPE}")
message(STATUS "  Shared libs:    ${BUILD_SHARED_LIBS}")
message(STATUS "  Examples:       ${BUILD_EXAMPLES}")
message(STATUS "  Tests:          ${BUILD_TESTS}")
message(STATUS "  Fuzzing:        ${CARLINKIT_FUZZ}")
message(STATUS "  Debug logging:  ${CARLINKIT_DEBUG}")
message(STATUS "")
