cmake_minimum_required(VERSION 3.14)
project(VehicleSim VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(VSIM_BUILD_TESTS "Build the unit tests" ON)
option(VSIM_WERROR "Treat compiler warnings as errors" OFF)
set(VSIM_SANITIZER "" CACHE STRING "Build with a sanitizer: thread, address (address also enables undefined)")

find_package(Threads REQUIRED)

# Warnings for our own code (not for GoogleTest).
add_library(vsim_warnings INTERFACE)
target_compile_options(vsim_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
if(VSIM_WERROR)
  target_compile_options(vsim_warnings INTERFACE -Werror)
endif()

# Sanitizers: everything linked into one program must be instrumented.
add_library(vsim_sanitize INTERFACE)
if(VSIM_SANITIZER STREQUAL "thread")
  target_compile_options(vsim_sanitize INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(vsim_sanitize INTERFACE -fsanitize=thread)
elseif(VSIM_SANITIZER STREQUAL "address")
  target_compile_options(vsim_sanitize INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer
                                                 -fno-sanitize-recover=undefined)
  target_link_options(vsim_sanitize INTERFACE -fsanitize=address,undefined)
elseif(NOT VSIM_SANITIZER STREQUAL "")
  message(FATAL_ERROR "VSIM_SANITIZER must be empty, 'thread' or 'address'")
endif()

# Core logic as a library, shared by the programs and the tests.
add_library(vehicle_core
  src/vehicle_signal.cpp
  src/can_frame.cpp
  src/filter.cpp
  src/alert.cpp
  src/latency_histogram.cpp
  src/sensors.cpp
  src/processor.cpp
  src/simulation.cpp
  src/telemetry.cpp
  src/udp.cpp
  src/dashboard.cpp
  src/options.cpp
)
target_include_directories(vehicle_core PUBLIC include)
target_link_libraries(vehicle_core PUBLIC Threads::Threads vsim_warnings vsim_sanitize)

# SocketCAN exists only on Linux.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(vehicle_core PRIVATE src/socketcan_bus.cpp)
  target_compile_definitions(vehicle_core PUBLIC VSIM_HAVE_SOCKETCAN=1)
endif()

add_executable(vehicle_sim src/main.cpp)
target_link_libraries(vehicle_sim PRIVATE vehicle_core)

add_executable(vehicle_dashboard src/dashboard_main.cpp)
target_link_libraries(vehicle_dashboard PRIVATE vehicle_core)

if(VSIM_BUILD_TESTS)
  # GoogleTest v1.15.2, pinned to its exact commit.
  include(FetchContent)
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG b514bdc898e2951020cbdca1304b75f5950d1f59 # v1.15.2
  )
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
  # GoogleTest must be instrumented too, or TSan reports false positives.
  target_link_libraries(gtest PRIVATE vsim_sanitize)
  target_link_libraries(gtest_main PRIVATE vsim_sanitize)

  enable_testing()
  include(GoogleTest)

  add_executable(unit_tests
    tests/test_alert.cpp
    tests/test_can_frame.cpp
    tests/test_ring_buffer.cpp
    tests/test_filter.cpp
    tests/test_latency_histogram.cpp
    tests/test_processor.cpp
    tests/test_sensors.cpp
    tests/test_telemetry.cpp
    tests/test_options.cpp
    tests/test_udp.cpp
    tests/test_simulation.cpp
  )
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(unit_tests PRIVATE tests/test_socketcan.cpp)
  endif()
  target_link_libraries(unit_tests PRIVATE vehicle_core GTest::gtest_main)
  gtest_discover_tests(unit_tests PROPERTIES LABELS unit DISCOVERY_TIMEOUT 30)

  # Long-running multi-threaded stress test. Duration: VSIM_STRESS_SECONDS
  # (default 5). Run it under ThreadSanitizer: -DVSIM_SANITIZER=thread
  add_executable(stress_tests tests/test_stress.cpp)
  target_link_libraries(stress_tests PRIVATE vehicle_core GTest::gtest_main)
  gtest_discover_tests(stress_tests PROPERTIES LABELS stress DISCOVERY_TIMEOUT 30)

  # The programs themselves: --help works, a short run exits cleanly.
  add_test(NAME cli.help COMMAND vehicle_sim --help)
  add_test(NAME cli.bad_option COMMAND vehicle_sim --bogus)
  set_tests_properties(cli.bad_option PROPERTIES WILL_FAIL TRUE)
  add_test(NAME cli.short_run COMMAND vehicle_sim --duration 1 --rate-scale 10 --no-udp --quiet)
  set_tests_properties(cli.short_run PROPERTIES PASS_REGULAR_EXPRESSION "RESULT bus=ring-buffer .* crc=0 ")
  add_test(NAME cli.dashboard_help COMMAND vehicle_dashboard --help)
  set_tests_properties(cli.help cli.bad_option cli.short_run cli.dashboard_help PROPERTIES LABELS cli)
endif()
