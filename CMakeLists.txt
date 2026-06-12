cmake_minimum_required(VERSION 3.16)

project(LinuxSysLearn
    VERSION 0.1.0
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SENSORCORE_ENABLE_ASAN "Build with AddressSanitizer" OFF)
option(SENSORCORE_ENABLE_TSAN "Build with ThreadSanitizer" OFF)

if(SENSORCORE_ENABLE_ASAN AND SENSORCORE_ENABLE_TSAN)
    message(FATAL_ERROR "AddressSanitizer and ThreadSanitizer cannot be enabled together")
endif()

find_package(Threads REQUIRED)

function(sensorcore_target_warnings target_name)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
endfunction()

function(sensorcore_target_sanitizers target_name)
    if(SENSORCORE_ENABLE_ASAN)
        target_compile_options(${target_name} PRIVATE -fsanitize=address -fno-omit-frame-pointer)
        target_link_options(${target_name} PRIVATE -fsanitize=address)
    endif()

    if(SENSORCORE_ENABLE_TSAN)
        target_compile_options(${target_name} PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
        target_link_options(${target_name} PRIVATE -fsanitize=thread)
    endif()
endfunction()

add_library(sensorcore STATIC
    src/Fd.cpp
    src/Logger.cpp
    src/Protocol.cpp
    src/Sampler.cpp
    src/Sensor.cpp)

target_include_directories(sensorcore
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(sensorcore PUBLIC Threads::Threads)
sensorcore_target_warnings(sensorcore)
sensorcore_target_sanitizers(sensorcore)

add_executable(sensord src/sensord.cpp)
target_link_libraries(sensord PRIVATE sensorcore)
sensorcore_target_warnings(sensord)
sensorcore_target_sanitizers(sensord)

add_executable(sensorctl src/sensorctl.cpp)
target_link_libraries(sensorctl PRIVATE sensorcore)
sensorcore_target_warnings(sensorctl)
sensorcore_target_sanitizers(sensorctl)

add_executable(ring_buffer_stress quality/ring_buffer_stress.cpp)
target_link_libraries(ring_buffer_stress PRIVATE sensorcore)
sensorcore_target_warnings(ring_buffer_stress)
sensorcore_target_sanitizers(ring_buffer_stress)

enable_testing()

find_package(GTest QUIET)
if(NOT TARGET GTest::gtest_main)
    set(_local_gtest_root "${CMAKE_CURRENT_SOURCE_DIR}/third_party/gtest-deb/usr")
    set(_local_gtest_lib_dir "${_local_gtest_root}/lib/x86_64-linux-gnu")
    if(EXISTS "${_local_gtest_lib_dir}/libgtest.a" AND EXISTS "${_local_gtest_lib_dir}/libgtest_main.a")
        add_library(GTest::gtest STATIC IMPORTED GLOBAL)
        set_target_properties(GTest::gtest PROPERTIES
            IMPORTED_LOCATION "${_local_gtest_lib_dir}/libgtest.a"
            INTERFACE_INCLUDE_DIRECTORIES "${_local_gtest_root}/include"
            INTERFACE_LINK_LIBRARIES Threads::Threads)

        add_library(GTest::gtest_main STATIC IMPORTED GLOBAL)
        set_target_properties(GTest::gtest_main PROPERTIES
            IMPORTED_LOCATION "${_local_gtest_lib_dir}/libgtest_main.a"
            INTERFACE_LINK_LIBRARIES "GTest::gtest;Threads::Threads")
    endif()
endif()

if(TARGET GTest::gtest_main)
    add_executable(sensorcore_tests
        tests/fd_test.cpp
        tests/logger_test.cpp
        tests/protocol_test.cpp
        tests/ring_buffer_test.cpp
        tests/sampler_test.cpp)
    target_link_libraries(sensorcore_tests PRIVATE sensorcore GTest::gtest_main)
    target_compile_features(sensorcore_tests PRIVATE cxx_std_17)
    sensorcore_target_warnings(sensorcore_tests)
    sensorcore_target_sanitizers(sensorcore_tests)

    add_test(NAME sensorcore_tests COMMAND sensorcore_tests)
    set_tests_properties(sensorcore_tests PROPERTIES
        ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
else()
    message(WARNING "GoogleTest was not found; tests will not be built")
endif()
